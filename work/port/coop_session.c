/* coop_session.c - see coop_session.h and coop_remote.h. C gnu11/gnu17, UDP (IPv6 dual stack
 * and IPv4), pthreads. Linux, Windows (MinGW-w64, winpthreads) and macOS. */
#ifdef _WIN32
#  ifndef _WIN32_WINNT
#    define _WIN32_WINNT 0x0600     /* inet_ntop, getaddrinfo, IPV6_V6ONLY */
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#else
#  ifndef _GNU_SOURCE
#    define _GNU_SOURCE
#  endif
#endif

#include "coop_session.h"
#include "coop_auth.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
typedef SOCKET cs_sock;
#  define CS_BAD INVALID_SOCKET
typedef int cs_socklen;
static void sock_close(cs_sock s) { closesocket(s); }
static int sock_nonblock(cs_sock s) { u_long on = 1; return ioctlsocket(s, FIONBIO, &on); }
static int net_up(void) { WSADATA w; return WSAStartup(MAKEWORD(2, 2), &w) == 0; }
static void net_down(void) { WSACleanup(); }
#else
#  include <arpa/inet.h>
#  include <fcntl.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <unistd.h>
typedef int cs_sock;
#  define CS_BAD (-1)
typedef socklen_t cs_socklen;
static void sock_close(cs_sock s) { close(s); }
static int sock_nonblock(cs_sock s) { int f = fcntl(s, F_GETFL, 0); return f < 0 ? -1 : fcntl(s, F_SETFL, f | O_NONBLOCK); }
static int net_up(void) { return 1; }
static void net_down(void) {}
#endif

#ifdef COOP_HAVE_VIDEO
#  include "coop_video.h"
#endif
#ifdef COOP_HAVE_AUDIO
#  include "coop_audio.h"
#endif

#ifndef PORT_BUILD_ID
#  define PORT_BUILD_ID "dev"
#endif
#define CS_STR2(x) #x
#define CS_STR(x) CS_STR2(x)

/* ---- clock ---------------------------------------------------------------------------- */
static uint64_t now_us(void)
{
#ifdef _WIN32
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)(c.QuadPart / f.QuadPart) * 1000000u + (uint64_t)(c.QuadPart % f.QuadPart) * 1000000u / (uint64_t)f.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
#endif
}
static uint32_t s_clock_off;   /* tests: cs_test_clock_offset_ms */
void cs_test_clock_offset_ms(uint32_t ms) { s_clock_off = ms; }
/* the 32-bit millisecond clock every timer here runs on: compare only by differences */
static uint32_t ms_of(uint64_t us) { return (uint32_t)(us / 1000u) + s_clock_off; }
static uint32_t now_ms(void) { return ms_of(now_us()); }

/* ---- small pure pieces ----------------------------------------------------------------- */
static const cs_quality k_quality[CS_QUALITY_N] = {
    /* Rates sized for game motion at low delay (no B-frames, 2-frame VBV): 6 / 12 Mbit/s left
     * 720p/1080p visibly blocky on the ROG Ally's 1080p screen. */
    { "Leve (540p 30)",          960,  540, 30,  3000 },
    { "Equilibrada (720p 60)",  1280,  720, 60, 10000 },
    { "Alta (1080p 60)",        1920, 1080, 60, 25000 },
};
const cs_quality* cs_quality_preset(int q)
{
    return &k_quality[q < 0 ? 0 : q >= CS_QUALITY_N ? CS_QUALITY_N - 1 : q];
}

const char* cs_build_id(void)
{
    return "if2-" PORT_BUILD_ID "-p" CS_STR(CS_PROTO_NUM) "." CS_STR(CS_NET_REV);
}

/* what two builds must share: the wire, not the commit */
static const char* net_part(const char* b)
{
    const char* p = strrchr(b, '-');
    return p ? p : b;
}

int cs_parse_addr(const char* in, char* host, size_t hostn, uint16_t* port, uint16_t def_port)
{
    if (!in || !host || !hostn || !port) return -1;
    while (*in == ' ' || *in == '\t') in++;
    size_t n = strlen(in);
    while (n && (in[n - 1] == ' ' || in[n - 1] == '\t' || in[n - 1] == '\r' || in[n - 1] == '\n')) n--;
    if (!n || n >= 256) return -1;
    char buf[256];
    memcpy(buf, in, n); buf[n] = 0;
    const char* h = buf;
    const char* p = NULL;
    size_t hl;
    if (buf[0] == '[') {
        char* e = strchr(buf, ']');
        if (!e || e == buf + 1) return -1;
        h = buf + 1; hl = (size_t)(e - h);
        if (e[1] == ':') p = e + 2;
        else if (e[1]) return -1;
    } else {
        char* c1 = strchr(buf, ':');
        if (c1 && strchr(c1 + 1, ':')) { hl = n; }          /* bare IPv6: no port */
        else if (c1) { hl = (size_t)(c1 - buf); p = c1 + 1; }
        else hl = n;
    }
    if (!hl || hl >= hostn) return -1;
    for (size_t i = 0; i < hl; i++)
        if (h[i] == ' ' || h[i] == '/' || h[i] == '[' || h[i] == ']') return -1;
    memcpy(host, h, hl); host[hl] = 0;
    if (p) {
        char* end; long v = strtol(p, &end, 10);
        if (end == p || *end || v < 1 || v > 65535) return -1;
        *port = (uint16_t)v;
    } else {
        if (!def_port) return -1;
        *port = def_port;
    }
    return 0;
}

static void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t* p, uint32_t v) { put16(p, (uint16_t)v); put16(p + 2, (uint16_t)(v >> 16)); }
static uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t get32(const uint8_t* p) { return (uint32_t)get16(p) | ((uint32_t)get16(p + 2) << 16); }
static uint32_t fnv1a(const uint8_t* p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}
static void put_str(uint8_t* p, const char* s, size_t cap)
{
    memset(p, 0, cap);
    if (s) { size_t l = strlen(s); memcpy(p, s, l < cap - 1 ? l : cap - 1); }
}
static void get_str(char* out, const uint8_t* p, size_t cap)
{
    memcpy(out, p, cap); out[cap - 1] = 0;
    for (size_t i = 0; out[i]; i++) if ((unsigned char)out[i] < 0x20) out[i] = '?';
}

typedef struct cs_hdr {
    uint8_t proto, type, flags, rx_loss;
    uint32_t session, seq, ts, echo_ts;
    uint16_t echo_delay, len;
} cs_hdr;

/* REJECT, and anything of another protocol, keep the frozen FNV-1a trailer (no key needed to
 * read why); the rest is sealed with the pairing key. */
static int pkt_legacy(uint8_t proto, uint8_t type) { return proto != (uint8_t)CS_PROTO || type == CS_T_REJECT; }

/* Returns the datagram's size. */
static size_t pkt_build(uint8_t* out, const cs_hdr* h, const uint8_t* payload, const uint8_t* key)
{
    put32(out, CS_MAGIC);
    out[4] = h->proto; out[5] = h->type; out[6] = h->flags; out[7] = h->rx_loss;
    put32(out + 8, h->session); put32(out + 12, h->seq); put32(out + 16, h->ts); put32(out + 20, h->echo_ts);
    put16(out + 24, h->echo_delay); put16(out + 26, h->len);
    if (h->len) memcpy(out + CS_HDR, payload, h->len);
    if (pkt_legacy(h->proto, h->type)) {
        put32(out + CS_HDR + h->len, fnv1a(out, CS_HDR + h->len));
        return CS_HDR + h->len + 4u;
    }
    cauth_hmac2(key, CAUTH_KEY, out, CS_HDR + h->len, NULL, 0, out + CS_HDR + h->len, CAUTH_MAC);
    return CS_HDR + h->len + CAUTH_MAC;
}
/* 0; -1: not one of ours, or damaged; -2: well formed but not sealed with this key (h is
 * filled in: a HELLO with the wrong code is answered as such). */
static int pkt_parse(const uint8_t* in, size_t n, cs_hdr* h, const uint8_t* key)
{
    if (n < CS_HDR + 4u || n > CS_MAX_PKT || get32(in) != CS_MAGIC) return -1;
    h->len = get16(in + 26);
    h->proto = in[4]; h->type = in[5]; h->flags = in[6]; h->rx_loss = in[7];
    h->session = get32(in + 8); h->seq = get32(in + 12); h->ts = get32(in + 16); h->echo_ts = get32(in + 20);
    h->echo_delay = get16(in + 24);
    if (pkt_legacy(h->proto, h->type)) {
        if ((size_t)CS_HDR + h->len + 4u != n) return -1;
        return get32(in + CS_HDR + h->len) == fnv1a(in, CS_HDR + h->len) ? 0 : -1;
    }
    if ((size_t)CS_HDR + h->len + CAUTH_MAC != n) return -1;
    uint8_t mac[CAUTH_MAC];
    cauth_hmac2(key, CAUTH_KEY, in, CS_HDR + h->len, NULL, 0, mac, sizeof mac);
    return cauth_equal(mac, in + CS_HDR + h->len, CAUTH_MAC) ? 0 : -2;
}

/* Copies of datagrams already seen (a replay from the peer's address): a 64-wide window. */
typedef struct cs_replay { int have; uint32_t hi; uint64_t bits; } cs_replay;
static int replay_ok(cs_replay* r, uint32_t seq)
{
    if (!r->have) { r->have = 1; r->hi = seq; r->bits = 1; return 1; }
    const int32_t d = (int32_t)(seq - r->hi);
    if (d > 0) { r->bits = d >= 64 ? 1 : (r->bits << d) | 1; r->hi = seq; return 1; }
    if (d <= -64) return 0;
    const uint64_t bit = 1ull << (unsigned)(-d);
    if (r->bits & bit) return 0;
    r->bits |= bit;
    return 1;
}

/* Strangers (HELLOs that are refused, challenged, or forged): a few replies and one log line
 * per address and time, so a flood costs a table lookup. */
#define RL_SLOTS 16
typedef struct cs_rl { struct sockaddr_storage a; uint32_t t, t_log; int tokens, used; uint32_t held; } cs_rl;
static int sa_same_ip(const struct sockaddr_storage* a, const struct sockaddr_storage* b)
{
    if (a->ss_family != b->ss_family) return 0;
    if (a->ss_family == AF_INET)
        return ((const struct sockaddr_in*)a)->sin_addr.s_addr == ((const struct sockaddr_in*)b)->sin_addr.s_addr;
    if (a->ss_family == AF_INET6)
        return !memcmp(&((const struct sockaddr_in6*)a)->sin6_addr, &((const struct sockaddr_in6*)b)->sin6_addr, 16);
    return 0;
}

/* Loss over the last 5 s, in one-second buckets. */
typedef struct cs_loss { uint32_t exp[5], got[5], t0; int idx, have; uint32_t hi; } cs_loss;
static void loss_reset(cs_loss* l) { memset(l, 0, sizeof *l); }
static void loss_roll(cs_loss* l, uint32_t now)
{
    if (!l->t0) { l->t0 = now; return; }
    int steps = 0;
    while ((int32_t)(now - l->t0) >= 1000 && steps < 6) {
        l->t0 += 1000; l->idx = (l->idx + 1) % 5; l->exp[l->idx] = l->got[l->idx] = 0; steps++;
    }
    if ((int32_t)(now - l->t0) >= 1000) l->t0 = now;
}
static void loss_rx(cs_loss* l, uint32_t seq, uint32_t now)
{
    loss_roll(l, now);
    if (!l->have) { l->have = 1; l->hi = seq; l->exp[l->idx]++; l->got[l->idx]++; return; }
    const int32_t d = (int32_t)(seq - l->hi);
    if (d > 0 && d < 100000) { l->exp[l->idx] += (uint32_t)d; l->hi = seq; }
    else if (d >= 100000 || d < -100000) { l->hi = seq; l->exp[l->idx]++; }   /* a restarted sender */
    l->got[l->idx]++;
}
static float loss_pct(const cs_loss* l)
{
    uint32_t e = 0, g = 0;
    for (int i = 0; i < 5; i++) { e += l->exp[i]; g += l->got[i]; }
    if (!e || g >= e) return 0.0f;
    return 100.0f * (float)(e - g) / (float)e;
}

/* ---- endpoint -------------------------------------------------------------------------- */
#define BTN_MIN_HOLD_MS 50u   /* a press the host feeds stays down at least this long (>= 2 frames) */

struct cs {
    pthread_mutex_t mu;
    pthread_t th;
    int th_run;
    atomic_int stop;
    int net_ref;
    int is_host;
    cs_opts o;
    char build[CS_BUILD_MAX];

    cs_sock sock;
    int family;
    uint16_t port;                    /* host: listening port */
    char target[256];                 /* join: what the player typed */
    uint16_t def_port;

    struct sockaddr_storage peer;
    cs_socklen peer_len;
    int have_peer;
    char peer_str[64], peer_ip[64], peer_name[32];

    uint8_t key[CAUTH_KEY];           /* from the pairing code */
    cs_replay rw;                     /* the peer's seqs, this session */
    uint64_t cookie;                  /* join: the host's CHALLENGE, echoed in HELLO */
    cs_rl rl[RL_SLOTS];               /* host: strangers */
    uint8_t last_tx[CS_MAX_PKT]; size_t last_tx_n;   /* the last HELLO (tests) */

    cr_state state;
    uint32_t session, nonce;
    uint32_t tx_seq;
    uint32_t peer_ts, peer_arr; int have_peer_ts;
    float rtt; int have_rtt;
    cs_loss loss;
    uint8_t peer_loss;
    uint32_t last_rx, t_state, t_hello, t_join, t_log;
    uint64_t next_tx_us;
    char err[200];
    int end_reason;                   /* CR_END_* once it ended by itself */

    /* join: the input path */
    cs_sample pad; uint16_t pad_acc; int have_pad;
    cs_sample hist[CS_HISTORY]; int hist_n; uint32_t in_seq;
    uint16_t video_port;

    /* host: the friend's input */
    uint32_t applied; int have_applied;
    /* a press stays down BTN_MIN_HOLD_MS: `holding` says which deadlines are live, so a zeroed
     * deadline never reads as "later" on a clock past 2^31 ms (24.9 days of uptime) */
    cs_sample cur; uint16_t last_btn, holding; uint32_t hold_until[16];
    uint16_t fed_btn; uint8_t fed_axes[6]; uint32_t fed_ms; int fed_dirty;
    uint32_t last_input; int input_stale; uint32_t t_stale_log;
    uint16_t peer_video_port;
    int peer_want_q, peer_split;
    uint32_t in_count, in_count_t;   /* samples per second, for the log */

    /* video (and the audio that rides with it) */
    int quality, video_on, video_restart, audio_on;
    uint32_t kbps_local, kbps_peer;
    uint32_t rate_target, rate_max;  /* host: the encoder's adaptive rate / ceiling; join: the host's */
    int peer_audio;                  /* join: the host sends audio */
    uint32_t t_rebind;               /* join: the last socket rebuilt (or the link lost) */

    cs_pad_sink sink; void* sink_user;
    cs_sample_fn sample_cb; void* sample_user;
    cs_drop_fn drop; void* drop_user;
    cs_counters ct;
};

static void set_err(cs_t* s, const char* fmt, const char* a, const char* b)
{
    char t[1024];   /* formatted aside: a and b may live in s too */
    snprintf(t, sizeof t, fmt, a ? a : "", b ? b : "");
    const size_t n = strlen(t) < sizeof s->err - 1 ? strlen(t) : sizeof s->err - 1;
    memcpy(s->err, t, n); s->err[n] = 0;
}

static void addr_to_str(const struct sockaddr* sa, char* ip, size_t ipn, char* full, size_t fulln)
{
    char b[64] = "?";
    uint16_t port = 0;
    if (sa->sa_family == AF_INET) {
        const struct sockaddr_in* a = (const struct sockaddr_in*)sa;
        inet_ntop(AF_INET, (const void*)&a->sin_addr, b, sizeof b);
        port = ntohs(a->sin_port);
        if (ip) snprintf(ip, ipn, "%s", b);
        if (full) snprintf(full, fulln, "%s:%u", b, port);
        return;
    }
    if (sa->sa_family == AF_INET6) {
        const struct sockaddr_in6* a = (const struct sockaddr_in6*)sa;
        port = ntohs(a->sin6_port);
        static const uint8_t mapped[12] = { 0,0,0,0,0,0,0,0,0,0,0xFF,0xFF };
        if (!memcmp(a->sin6_addr.s6_addr, mapped, 12)) {     /* an IPv4 friend on the dual-stack socket */
            inet_ntop(AF_INET, (const void*)(a->sin6_addr.s6_addr + 12), b, sizeof b);
            if (ip) snprintf(ip, ipn, "%s", b);
            if (full) snprintf(full, fulln, "%s:%u", b, port);
        } else {
            inet_ntop(AF_INET6, (const void*)&a->sin6_addr, b, sizeof b);
            if (ip) snprintf(ip, ipn, "%s", b);
            if (full) snprintf(full, fulln, "[%s]:%u", b, port);
        }
        return;
    }
    if (ip) snprintf(ip, ipn, "?");
    if (full) snprintf(full, fulln, "?");
}

static int addr_eq(const struct sockaddr_storage* a, const struct sockaddr_storage* b)
{
    if (a->ss_family != b->ss_family) return 0;
    if (a->ss_family == AF_INET) {
        const struct sockaddr_in *x = (const struct sockaddr_in*)a, *y = (const struct sockaddr_in*)b;
        return x->sin_port == y->sin_port && x->sin_addr.s_addr == y->sin_addr.s_addr;
    }
    if (a->ss_family == AF_INET6) {
        const struct sockaddr_in6 *x = (const struct sockaddr_in6*)a, *y = (const struct sockaddr_in6*)b;
        return x->sin6_port == y->sin6_port && !memcmp(&x->sin6_addr, &y->sin6_addr, sizeof x->sin6_addr);
    }
    return 0;
}

static uint32_t rand32(void)
{
    static atomic_uint ctr;
    uint64_t x = now_us() ^ ((uint64_t)(uintptr_t)&ctr << 16) ^ ((uint64_t)atomic_fetch_add(&ctr, 0x9E3779B9u) << 32);
    x ^= x >> 33; x *= 0xff51afd7ed558ccdull; x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ull; x ^= x >> 33;
    return (uint32_t)x ? (uint32_t)x : 1u;
}

static const char* state_name(cr_state st)
{
    switch (st) {
    case CR_OFF: return "off"; case CR_HOSTING: return "hosting"; case CR_JOINING: return "joining";
    case CR_CONNECTED: return "connected"; case CR_LOST: return "lost";
    }
    return "?";
}

/* Under mu. */
static void send_locked(cs_t* s, uint8_t type, const uint8_t* payload, uint16_t len)
{
    if (s->sock == CS_BAD || !s->have_peer) return;
    cs_hdr h; memset(&h, 0, sizeof h);
    const uint32_t now = now_ms();
    h.proto = (uint8_t)CS_PROTO; h.type = type;
    h.session = s->session; h.seq = ++s->tx_seq; h.ts = now; h.len = len;
    const float lp = loss_pct(&s->loss);
    h.rx_loss = s->loss.have ? (uint8_t)(lp > 100.0f ? 100 : lp + 0.5f) : 255;
    if (s->have_peer_ts) {
        const uint32_t d = now - s->peer_arr;
        h.flags |= 1; h.echo_ts = s->peer_ts; h.echo_delay = d > 65535u ? 65535u : (uint16_t)d;
    }
    uint8_t pkt[CS_MAX_PKT];
    const size_t n = pkt_build(pkt, &h, payload, s->key);
    if (type == CS_T_HELLO) { memcpy(s->last_tx, pkt, n); s->last_tx_n = n; }
    if (s->drop && s->drop(s->drop_user, type, h.seq)) { s->ct.tx++; return; }
    if (sendto(s->sock, (const char*)pkt, (int)n, 0, (const struct sockaddr*)&s->peer, s->peer_len) == (int)n)
        s->ct.tx++;
}

/* host: may a stranger at `from` get a reply now (*log: and a log line)? Under mu. */
static int rl_allow(cs_t* s, const struct sockaddr_storage* from, uint32_t now, int* log, uint32_t* held)
{
    cs_rl* e = NULL;
    cs_rl* old = &s->rl[0];
    for (int i = 0; i < RL_SLOTS; i++) {
        if (s->rl[i].used && sa_same_ip(&s->rl[i].a, from)) { e = &s->rl[i]; break; }
        if (!s->rl[i].used || (int32_t)(s->rl[i].t - old->t) < 0) old = &s->rl[i];
    }
    if (!e) {
        e = old;
        memset(e, 0, sizeof *e);
        e->a = *from; e->used = 1; e->tokens = 5; e->t = now; e->t_log = now - 20000u;
    }
    /* 2 replies a second, 5 in a burst */
    const uint32_t dt = now - e->t;
    if (dt >= 500u) { e->tokens += (int)(dt / 500u); if (e->tokens > 5) e->tokens = 5; e->t = now; }
    const int ok = e->tokens > 0;
    if (ok) e->tokens--; else { e->held++; s->ct.rate_limited++; }
    *log = now - e->t_log >= 10000u;
    if (*log) { e->t_log = now; *held = e->held; e->held = 0; } else *held = 0;
    return ok;
}

/* host: the cookie a stranger at `from` must echo: an HMAC of its address and the 30 s epoch */
static uint64_t cookie_for(const cs_t* s, const struct sockaddr_storage* from, uint32_t epoch)
{
    uint8_t m[32]; size_t n = 0;
    memset(m, 0, sizeof m);
    m[n++] = 'C'; m[n++] = (uint8_t)from->ss_family;
    if (from->ss_family == AF_INET) {
        const struct sockaddr_in* a = (const struct sockaddr_in*)from;
        memcpy(m + n, &a->sin_addr, 4); n += 4; memcpy(m + n, &a->sin_port, 2); n += 2;
    } else if (from->ss_family == AF_INET6) {
        const struct sockaddr_in6* a = (const struct sockaddr_in6*)from;
        memcpy(m + n, &a->sin6_addr, 16); n += 16; memcpy(m + n, &a->sin6_port, 2); n += 2;
    }
    put32(m + n, epoch); n += 4;
    uint8_t out[8];
    cauth_hmac2(s->key, CAUTH_KEY, m, n, NULL, 0, out, sizeof out);
    uint64_t c = 0;
    for (int i = 0; i < 8; i++) c |= (uint64_t)out[i] << (8 * i);
    return c ? c : 1;
}
static uint64_t get64(const uint8_t* p) { return (uint64_t)get32(p) | (uint64_t)get32(p + 4) << 32; }
static void put64(uint8_t* p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }

/* A REJECT to someone who is not (or not yet) the peer. Under mu. */
static void send_reject_to(cs_t* s, const struct sockaddr_storage* to, cs_socklen tolen, uint8_t reason, uint32_t nonce)
{
    uint8_t pl[56]; memset(pl, 0, sizeof pl);
    pl[0] = reason; put32(pl + 4, nonce); put_str(pl + 8, s->build, CS_BUILD_MAX);
    cs_hdr h; memset(&h, 0, sizeof h);
    h.proto = (uint8_t)CS_PROTO; h.type = CS_T_REJECT; h.seq = ++s->tx_seq; h.ts = now_ms(); h.len = sizeof pl;
    h.rx_loss = 255;
    uint8_t pkt[CS_MAX_PKT];
    const size_t n = pkt_build(pkt, &h, pl, s->key);
    if (s->drop && s->drop(s->drop_user, CS_T_REJECT, h.seq)) return;
    sendto(s->sock, (const char*)pkt, (int)n, 0, (const struct sockaddr*)to, tolen);
}

/* host: "prove you are at that address": the cookie for it, sealed, to a stranger. Under mu. */
static void send_challenge_to(cs_t* s, const struct sockaddr_storage* to, cs_socklen tolen, uint32_t nonce, uint32_t now)
{
    uint8_t pl[CS_CHAL_LEN]; memset(pl, 0, sizeof pl);
    put32(pl, nonce); put64(pl + 8, cookie_for(s, to, now / 30000u));
    cs_hdr h; memset(&h, 0, sizeof h);
    h.proto = (uint8_t)CS_PROTO; h.type = CS_T_CHALLENGE; h.seq = ++s->tx_seq; h.ts = now; h.len = sizeof pl;
    h.rx_loss = 255;
    uint8_t pkt[CS_MAX_PKT];
    const size_t n = pkt_build(pkt, &h, pl, s->key);
    s->ct.challenges++;
    if (s->drop && s->drop(s->drop_user, CS_T_CHALLENGE, h.seq)) return;
    sendto(s->sock, (const char*)pkt, (int)n, 0, (const struct sockaddr*)to, tolen);
}

static void send_hello_locked(cs_t* s)
{
    uint8_t pl[CS_HELLO_LEN]; memset(pl, 0, sizeof pl);
    put32(pl, s->nonce); put16(pl + 4, s->video_port); pl[6] = (uint8_t)s->quality;
    put_str(pl + 8, s->build, CS_BUILD_MAX);
    const char* who = getenv("USER");
    if (!who || !*who) who = getenv("USERNAME");
    put_str(pl + 56, who && *who ? who : "amigo", 32);
    put64(pl + 88, s->cookie);
    const uint32_t keep = s->session;
    s->session = 0;
    send_locked(s, CS_T_HELLO, pl, sizeof pl);
    s->session = keep;
    s->t_hello = now_ms();
}

static void send_welcome_locked(cs_t* s, uint32_t nonce)
{
    const cs_quality* q = cs_quality_preset(s->quality);
    uint8_t pl[64]; memset(pl, 0, sizeof pl);
    put32(pl, nonce); put16(pl + 4, (uint16_t)q->width); put16(pl + 6, (uint16_t)q->height);
    pl[8] = (uint8_t)q->fps; pl[9] = (uint8_t)s->quality; pl[10] = (uint8_t)(s->o.split != 0);
    put32(pl + 12, (uint32_t)q->kbps); put_str(pl + 16, s->build, CS_BUILD_MAX);
    send_locked(s, CS_T_WELCOME, pl, sizeof pl);
}

static uint16_t clamp16(uint32_t v) { return v > 65535u ? 65535u : (uint16_t)v; }

/* STATE: +0 u32 kbps sent, +4 quality, +5 split, +6 flags (1 = audio), +7 0,
 *        +8 u16 the encoder's adaptive kbps, +10 u16 the preset's ceiling */
static void send_state_locked(cs_t* s)
{
    uint8_t pl[12]; memset(pl, 0, sizeof pl);
    put32(pl, s->kbps_local); pl[4] = (uint8_t)s->quality; pl[5] = (uint8_t)(s->o.split != 0);
    pl[6] = (uint8_t)(s->audio_on ? 1 : 0);
    put16(pl + 8, clamp16(s->rate_target)); put16(pl + 10, clamp16(s->rate_max));
    send_locked(s, CS_T_STATE, pl, sizeof pl);
}

static void put_sample(uint8_t* p, const cs_sample* x)
{
    put16(p, x->buttons); p[2] = x->lx; p[3] = x->ly; p[4] = x->rx; p[5] = x->ry; p[6] = x->l2; p[7] = x->r2;
}
static void get_sample(cs_sample* x, const uint8_t* p)
{
    x->buttons = get16(p); x->lx = p[2]; x->ly = p[3]; x->rx = p[4]; x->ry = p[5]; x->l2 = p[6]; x->r2 = p[7];
}

/* INPUT: +0 u32 seq of the newest sample, +4 count, +5 quality wanted, +8 u32 kbps received,
 *        +12 count x 8-byte samples, newest first */
static void send_input_locked(cs_t* s)
{
    uint8_t pl[12 + CS_SAMPLE_BYTES * CS_HISTORY]; memset(pl, 0, sizeof pl);
    put32(pl, s->in_seq); pl[4] = (uint8_t)s->hist_n; pl[5] = (uint8_t)s->quality;
    put32(pl + 8, s->kbps_local);
    for (int i = 0; i < s->hist_n; i++) put_sample(pl + 12 + CS_SAMPLE_BYTES * i, &s->hist[i]);   /* newest first */
    send_locked(s, CS_T_INPUT, pl, (uint16_t)(12 + CS_SAMPLE_BYTES * s->hist_n));
}

static void send_bye_locked(cs_t* s, uint8_t reason)
{
    uint8_t pl[4] = { reason, 0, 0, 0 };
    for (int i = 0; i < 3; i++) send_locked(s, CS_T_DISCONNECT, pl, sizeof pl);
}

/* join: one sample into the history (newest first). Under mu. */
static void push_sample_locked(cs_t* s, const cs_sample* p)
{
    memmove(&s->hist[1], &s->hist[0], sizeof s->hist[0] * (CS_HISTORY - 1));
    s->hist[0] = *p;
    if (s->hist_n < CS_HISTORY) s->hist_n++;
    s->in_seq++;
}

static void set_state(cs_t* s, cr_state st)
{
    if (s->state == st) return;
    s->state = st;
    s->t_state = now_ms();
    if (st == CR_CONNECTED) { s->t_log = s->t_state; s->in_count = 0; }   /* first link line 10 s in */
}

/* host: what to feed the pad now; marks fed_dirty when it changed. Under mu. */
static void feed_compute(cs_t* s, uint32_t now)
{
    uint16_t out = s->cur.buttons;
    for (int i = 0; i < 16; i++) {
        const uint16_t bit = (uint16_t)(1u << i);
        if (!(s->holding & bit)) continue;
        if ((int32_t)(s->hold_until[i] - now) > 0) out |= bit;   /* a 50 ms window: the difference never wraps */
        else s->holding &= (uint16_t)~bit;
    }
    const uint8_t ax[6] = { s->cur.lx, s->cur.ly, s->cur.rx, s->cur.ry, s->cur.l2, s->cur.r2 };
    if (out != s->fed_btn || memcmp(ax, s->fed_axes, 6) || now - s->fed_ms >= 100u) {
        s->fed_btn = out; memcpy(s->fed_axes, ax, 6); s->fed_dirty = 1;
    }
}

/* host: samples newest-first, `newest` = seq of [0]. Applies the unseen ones in order. Under mu.
 * Collects them for the test callback into out (oldest first). */
static int apply_input_locked(cs_t* s, uint32_t newest, int count, const cs_sample* smp, uint32_t now,
                              uint32_t* out_seq, cs_sample* out_smp)
{
    int nout = 0;
    if (s->have_applied) {
        const int32_t gap = (int32_t)(newest - s->applied);
        if (gap <= 0) return 0;                                 /* old or duplicate */
        if (gap > 100000) s->have_applied = 0;                  /* the friend restarted */
        else if (gap > count) s->ct.samples_lost += (uint64_t)(gap - count);
    }
    for (int i = count - 1; i >= 0; i--) {
        const uint32_t seq = newest - (uint32_t)i;
        if (s->have_applied && (int32_t)(seq - s->applied) <= 0) continue;
        const cs_sample* p = &smp[i];
        const uint16_t rise = (uint16_t)(p->buttons & ~s->last_btn);
        for (int b = 0; b < 16; b++)
            if (rise >> b & 1u) { s->hold_until[b] = now + BTN_MIN_HOLD_MS; s->holding |= (uint16_t)(1u << b); }
        s->last_btn = p->buttons;
        s->cur = *p;
        s->applied = seq; s->have_applied = 1;
        s->ct.samples++; s->in_count++;
        if (out_seq && nout < CS_HISTORY) { out_seq[nout] = seq; out_smp[nout] = *p; nout++; }
    }
    return nout;
}

static void host_new_peer_locked(cs_t* s, const struct sockaddr_storage* from, cs_socklen fl)
{
    s->peer = *from; s->peer_len = fl; s->have_peer = 1;
    addr_to_str((const struct sockaddr*)from, s->peer_ip, sizeof s->peer_ip, s->peer_str, sizeof s->peer_str);
    s->session = rand32();
    s->have_peer_ts = 0; s->have_rtt = 0; loss_reset(&s->loss); s->peer_loss = 255;
    s->have_applied = 0; s->last_btn = 0; s->holding = 0; memset(s->hold_until, 0, sizeof s->hold_until);
    memset(&s->rw, 0, sizeof s->rw);
    s->cur = cs_neutral();
    s->last_input = now_ms(); s->input_stale = 0;
    s->kbps_peer = 0;
}

/* host: P2's pad to rest (the friend went quiet or the link is lost). Under mu. */
static void rest_pad_locked(cs_t* s)
{
    s->cur = cs_neutral();
    s->last_btn = 0;
    s->holding = 0;
    memset(s->hold_until, 0, sizeof s->hold_until);
    s->ct.neutral_feeds++;
}

typedef struct cs_actions {
    int video_start, video_stop, pad_clear, pad_feed, keyframe, rebind;
    cs_sample feed;
    char vip[64]; uint16_t vport; int q;
    int nsamples; uint32_t sseq[CS_HISTORY]; cs_sample ssmp[CS_HISTORY];
} cs_actions;

static void rx_one(cs_t* s, const uint8_t* buf, size_t n, const struct sockaddr_storage* from, cs_socklen fl, cs_actions* act)
{
    cs_hdr h;
    const int pr = pkt_parse(buf, n, &h, s->key);
    if (pr == -1) { s->ct.rejected++; return; }
    const uint32_t now = now_ms();
    const int from_peer = s->have_peer && addr_eq(from, &s->peer);

    if (s->is_host) {
        if (h.type == CS_T_HELLO) {
            if (h.len < 88) { s->ct.rejected++; return; }
            const uint8_t* pl = buf + CS_HDR;
            const uint32_t nonce = get32(pl);
            char fb[CS_BUILD_MAX], name[32], who[64];
            get_str(fb, pl + 8, CS_BUILD_MAX); get_str(name, pl + 56, 32);
            addr_to_str((const struct sockaddr*)from, NULL, 0, who, sizeof who);
            int log = 0; uint32_t held = 0;
            if (h.proto != CS_PROTO || (!s->o.any_build && strcmp(net_part(fb), net_part(s->build)))) {
                const uint8_t why = h.proto != CS_PROTO ? CS_REJ_PROTO : CS_REJ_BUILD;
                if (rl_allow(s, from, now, &log, &held)) send_reject_to(s, from, fl, why, nonce);
                s->ct.refused_peers++;
                if (log) fprintf(stderr, "[coop session] refused %s (%s): build %s, this host runs %s (%u more held back)\n", who, name, fb, s->build, held);
                return;
            }
            if (pr != 0 || h.len < CS_HELLO_LEN) {
                /* the right build with the wrong code (or none): say so, a few times at most */
                s->ct.bad_mac++;
                if (rl_allow(s, from, now, &log, &held)) send_reject_to(s, from, fl, CS_REJ_CODE, nonce);
                s->ct.refused_peers++;
                if (log) fprintf(stderr, "[coop session] refused %s (%s): wrong pairing code (%u more held back)\n", who, name, held);
                return;
            }
            /* busy: another friend is connected and alive */
            if (s->have_peer && !from_peer && s->state == CR_CONNECTED && now - s->last_rx < (s->o.lost_ms ? s->o.lost_ms : CS_LOST_MS)) {
                if (rl_allow(s, from, now, &log, &held)) send_reject_to(s, from, fl, CS_REJ_BUSY, nonce);
                s->ct.refused_peers++;
                if (log) fprintf(stderr, "[coop session] refused %s (%s): already playing with %s\n", who, name, s->peer_str);
                return;
            }
            /* an address that has not answered yet: the HELLO is genuine (sealed) but may be a
             * copy sent from anywhere; only one that echoes the cookie for its own address
             * proves the friend is there -- and the video goes nowhere else */
            if (!from_peer) {
                const uint64_t c = get64(pl + 88), e = now / 30000u;
                if (!c || (c != cookie_for(s, from, (uint32_t)e) && c != cookie_for(s, from, (uint32_t)e - 1u))) {
                    if (rl_allow(s, from, now, &log, &held)) send_challenge_to(s, from, fl, nonce, now);
                    return;
                }
            } else if (!replay_ok(&s->rw, h.seq)) { s->ct.replayed++; return; }
            const int fresh = !from_peer || nonce != s->nonce || s->state != CR_CONNECTED;
            if (!from_peer || nonce != s->nonce) host_new_peer_locked(s, from, fl);
            if (!from_peer) replay_ok(&s->rw, h.seq);
            s->nonce = nonce;
            snprintf(s->peer_name, sizeof s->peer_name, "%s", name);
            s->peer_video_port = get16(pl + 4);
            s->peer_want_q = pl[6] < CS_QUALITY_N ? pl[6] : CS_QUALITY_N - 1;
            s->peer_ts = h.ts; s->peer_arr = now; s->have_peer_ts = 1;
            s->last_rx = now; s->ct.rx++;
            loss_rx(&s->loss, h.seq, now);
            const int q = s->o.quality < s->peer_want_q ? s->o.quality : s->peer_want_q;
            if (!fresh) act->keyframe = 1;   /* the friend asked again: its decoder may be starting over */
            if (fresh) {
                s->quality = q;
                const cs_quality* qp = cs_quality_preset(q);
                fprintf(stderr, "[coop session] friend %s (%s) connected: session 0x%08X, video -> %s port %u, %s %dx%d@%d %d kbps\n",
                        s->peer_str, s->peer_name, s->session, s->peer_ip, s->peer_video_port, qp->name, qp->width, qp->height, qp->fps, qp->kbps);
                set_state(s, CR_CONNECTED);
                act->video_start = 1;
            }
            send_welcome_locked(s, nonce);
            return;
        }
        if (pr != 0) { s->ct.bad_mac++; s->ct.rejected++; return; }
        if (!from_peer || h.session != s->session || h.proto != CS_PROTO) { s->ct.rejected++; return; }
        if (!replay_ok(&s->rw, h.seq)) { s->ct.replayed++; return; }
        s->ct.rx++;
        s->last_rx = now;
        s->peer_ts = h.ts; s->peer_arr = now; s->have_peer_ts = 1;
        s->peer_loss = h.rx_loss;
        loss_rx(&s->loss, h.seq, now);
        if (h.flags & 1) {
            const int32_t rtt = (int32_t)(now - h.echo_ts) - (int32_t)h.echo_delay;
            if (rtt >= 0 && rtt < 10000) { s->rtt = s->have_rtt ? s->rtt + ((float)rtt - s->rtt) / 8.0f : (float)rtt; s->have_rtt = 1; }
        }
        if (h.type == CS_T_DISCONNECT) {
            fprintf(stderr, "[coop session] friend %s left (session 0x%08X): waiting for a friend\n", s->peer_str, s->session);
            set_state(s, CR_HOSTING);
            s->have_peer = 0; s->have_peer_ts = 0;
            act->video_stop = 1; act->pad_clear = 1;
            return;
        }
        if (s->state == CR_LOST) {
            fprintf(stderr, "[coop session] friend %s is back (session 0x%08X)\n", s->peer_str, s->session);
            set_state(s, CR_CONNECTED);
            act->video_start = 1;
        }
        if (h.type == CS_T_INPUT && h.len >= 12) {
            const uint8_t* pl = buf + CS_HDR;
            int cnt = pl[4];
            if (cnt < 1 || cnt > CS_HISTORY || h.len < 12 + CS_SAMPLE_BYTES * cnt) { s->ct.rejected++; return; }
            s->last_input = now;
            if (s->input_stale) { s->input_stale = 0; fprintf(stderr, "[coop session] friend input is back\n"); }
            const int want = pl[5] < CS_QUALITY_N ? pl[5] : CS_QUALITY_N - 1;
            if (want != s->peer_want_q) {
                s->peer_want_q = want;
                const int q = s->o.quality < want ? s->o.quality : want;
                if (q != s->quality) { s->quality = q; s->video_restart = 1; }
            }
            s->kbps_peer = get32(pl + 8);
            cs_sample smp[CS_HISTORY];
            for (int i = 0; i < cnt; i++) get_sample(&smp[i], pl + 12 + CS_SAMPLE_BYTES * i);
            act->nsamples += apply_input_locked(s, get32(pl), cnt, smp, now,
                                                act->nsamples < CS_HISTORY ? act->sseq + act->nsamples : NULL,
                                                act->nsamples < CS_HISTORY ? act->ssmp + act->nsamples : NULL);
            if (act->nsamples > CS_HISTORY) act->nsamples = CS_HISTORY;
        }
        return;
    }

    /* join */
    if (!from_peer) { s->ct.rejected++; return; }
    if (h.type == CS_T_REJECT && h.len >= 56) {
        const uint8_t* pl = buf + CS_HDR;
        if (get32(pl + 4) != s->nonce) { s->ct.rejected++; return; }
        char hb[CS_BUILD_MAX]; get_str(hb, pl + 8, CS_BUILD_MAX);
        if (pl[0] == CS_REJ_BUSY) set_err(s, "O host já está jogando com outra pessoa.%s%s", NULL, NULL);
        else if (pl[0] == CS_REJ_CODE) set_err(s, "Código errado: confira o código que aparece no painel Online do host.%s%s", NULL, NULL);
        else if (pl[0] == CS_REJ_PROTO) set_err(s, "Versão diferente: o host roda %s e você %s. Usem o mesmo executável.", hb, s->build);
        else set_err(s, "Versão diferente: o host roda %s e você %s. Usem o mesmo executável.", hb, s->build);
        s->end_reason = pl[0] == CS_REJ_CODE ? CR_END_CODE : CR_END_REFUSED;
        fprintf(stderr, "[coop session] REFUSED by %s: %s\n", s->peer_str, s->err);
        set_state(s, CR_OFF);
        atomic_store(&s->stop, 2);   /* the thread ends; the handle stays for the status */
        return;
    }
    if (h.proto != CS_PROTO) { s->ct.rejected++; return; }
    if (pr != 0) { s->ct.bad_mac++; s->ct.rejected++; return; }
    if (h.type == CS_T_CHALLENGE) {
        /* the host wants this address proven: the same HELLO again, with its cookie */
        if (h.len < CS_CHAL_LEN || get32(buf + CS_HDR) != s->nonce) { s->ct.rejected++; return; }
        s->cookie = get64(buf + CS_HDR + 8);
        if (s->state == CR_JOINING || s->state == CR_LOST) send_hello_locked(s);
        return;
    }
    if (h.type == CS_T_WELCOME) {
        if (h.len < 64) { s->ct.rejected++; return; }
        const uint8_t* pl = buf + CS_HDR;
        if (get32(pl) != s->nonce) { s->ct.rejected++; return; }
        const int was = s->state;
        if (h.session != s->session) { loss_reset(&s->loss); s->have_rtt = 0; memset(&s->rw, 0, sizeof s->rw); }
        if (!replay_ok(&s->rw, h.seq)) { s->ct.replayed++; return; }
        s->session = h.session;
        s->peer_split = pl[10];
        s->ct.rx++; s->last_rx = now;
        s->peer_ts = h.ts; s->peer_arr = now; s->have_peer_ts = 1;
        loss_rx(&s->loss, h.seq, now);
        if (was != CR_CONNECTED) {
            fprintf(stderr, "[coop session] %s %s: session 0x%08X, video %ux%u@%u %u kbps (preset %u)\n",
                    was == CR_LOST ? "reconnected to" : "connected to", s->peer_str, s->session,
                    get16(pl + 4), get16(pl + 6), pl[8], get32(pl + 12), pl[9]);
            set_state(s, CR_CONNECTED);
            s->err[0] = 0;
        }
        return;
    }
    if (h.session != s->session || !s->session) { s->ct.rejected++; return; }
    if (!replay_ok(&s->rw, h.seq)) { s->ct.replayed++; return; }
    s->ct.rx++; s->last_rx = now;
    s->peer_ts = h.ts; s->peer_arr = now; s->have_peer_ts = 1;
    s->peer_loss = h.rx_loss;
    loss_rx(&s->loss, h.seq, now);
    if (h.flags & 1) {
        const int32_t rtt = (int32_t)(now - h.echo_ts) - (int32_t)h.echo_delay;
        if (rtt >= 0 && rtt < 10000) { s->rtt = s->have_rtt ? s->rtt + ((float)rtt - s->rtt) / 8.0f : (float)rtt; s->have_rtt = 1; }
    }
    if (h.type == CS_T_DISCONNECT) {
        set_err(s, "O host encerrou a sessão.%s%s", NULL, NULL);
        s->end_reason = CR_END_HOST_LEFT;
        fprintf(stderr, "[coop session] the host %s ended the session\n", s->peer_str);
        set_state(s, CR_OFF);
        atomic_store(&s->stop, 2);
        return;
    }
    if (s->state == CR_LOST) {   /* the host never stopped: its STATE is back */
        fprintf(stderr, "[coop session] link to %s is back\n", s->peer_str);
        set_state(s, CR_CONNECTED);
    }
    if (h.type == CS_T_STATE && h.len >= 12) {
        const uint8_t* pl = buf + CS_HDR;
        s->kbps_peer = get32(pl);
        s->peer_split = pl[5];
        s->peer_audio = pl[6] & 1;
        s->rate_target = get16(pl + 8);
        s->rate_max = get16(pl + 10);
    }
}

/* Timers. Under mu. */
static void tick_locked(cs_t* s, uint64_t tus, cs_actions* act)
{
    const uint32_t now = ms_of(tus);
    const uint32_t lost_ms = s->o.lost_ms ? s->o.lost_ms : CS_LOST_MS;
    loss_roll(&s->loss, now);
    if (s->is_host) {
        if (s->state == CR_CONNECTED && now - s->last_rx > lost_ms) {
            fprintf(stderr, "[coop session] friend %s lost (%u ms silent): P2 at rest, waiting for them to come back\n", s->peer_str, now - s->last_rx);
            set_state(s, CR_LOST);
            act->video_stop = 1;
            rest_pad_locked(s);
            s->input_stale = 1;
        }
        if (s->state == CR_CONNECTED && !s->input_stale && now - s->last_input > CS_INPUT_STALE_MS) {
            /* the link may still be up (STATE goes out, HELLOs come in) but no pad for a while:
             * P2 stops instead of running on the last stick */
            s->input_stale = 1;
            rest_pad_locked(s);
            if (now - s->t_stale_log >= 5000u) {
                s->t_stale_log = now;
                fprintf(stderr, "[coop session] no input from %s for %u ms: P2 at rest until it comes back\n", s->peer_str, now - s->last_input);
            }
        }
        if (s->state == CR_LOST && s->have_peer) {
            /* keep the port plugged in and at rest (cellPad would also rest a stale report) */
            feed_compute(s, now);
            if (s->fed_dirty) {
                s->fed_dirty = 0; s->fed_ms = now;
                act->pad_feed = 1;
                act->feed = cs_neutral();
            }
        }
        if (s->state == CR_CONNECTED) {
            if (s->video_restart) { s->video_restart = 0; act->video_stop = act->video_start = 1; }
            if ((int64_t)(tus - s->next_tx_us) >= 0) {
                send_state_locked(s);
                s->next_tx_us = tus + 1000000u / CS_STATE_HZ;
            }
            feed_compute(s, now);
            if (s->fed_dirty) {
                s->fed_dirty = 0; s->fed_ms = now;
                act->pad_feed = 1;
                act->feed.buttons = s->fed_btn;
                act->feed.lx = s->fed_axes[0]; act->feed.ly = s->fed_axes[1]; act->feed.rx = s->fed_axes[2]; act->feed.ry = s->fed_axes[3];
                act->feed.l2 = s->fed_axes[4]; act->feed.r2 = s->fed_axes[5];
            }
        }
    } else {
        if (s->state == CR_JOINING) {
            if (now - s->t_hello >= CS_HELLO_RETRY_MS) send_hello_locked(s);
            if (now - s->t_join >= CS_JOIN_GIVEUP_MS) {
                set_err(s, "Sem resposta de %s. Confira o endereço, se o host clicou em Hospedar e a porta UDP (Tailscale: ACL).%s", s->target, NULL);
                s->end_reason = CR_END_NO_ANSWER;
                fprintf(stderr, "[coop session] no answer from %s in %u s: giving up\n", s->peer_str, CS_JOIN_GIVEUP_MS / 1000u);
                set_state(s, CR_OFF);
                atomic_store(&s->stop, 2);
            }
        } else if (s->state == CR_CONNECTED) {
            if (now - s->last_rx > lost_ms) {
                fprintf(stderr, "[coop session] host %s lost (%u ms silent): reconnecting\n", s->peer_str, now - s->last_rx);
                set_state(s, CR_LOST);
                s->t_rebind = now;
            } else if (!s->o.manual_input && (int64_t)(tus - s->next_tx_us) >= 0) {
                cs_sample p = s->pad;
                if (!s->have_pad) p = cs_neutral();
                p.buttons |= s->pad_acc; s->pad_acc = 0;
                push_sample_locked(s, &p);
                send_input_locked(s);
                s->next_tx_us += 1000000u / CS_INPUT_HZ;
                if ((int64_t)(tus - s->next_tx_us) > 50000) s->next_tx_us = tus;   /* fell behind: no burst */
            }
        } else if (s->state == CR_LOST) {
            if (now - s->t_rebind >= (s->o.rebind_ms ? s->o.rebind_ms : CS_REBIND_MS)) {
                s->t_rebind = now;
                act->rebind = 1;     /* the session thread rebuilds the socket, out of mu */
            } else if (now - s->t_hello >= CS_RECONNECT_MS) send_hello_locked(s);
        }
    }
    if (s->state == CR_CONNECTED && now - s->t_log >= 10000u) {
        s->t_log = now;
        const float lp = loss_pct(&s->loss);
        char there[8];
        if (s->peer_loss == 255) snprintf(there, sizeof there, "?"); else snprintf(there, sizeof there, "%u%%", s->peer_loss);
        fprintf(stderr, "[coop session] %s %s: rtt %.0f ms, loss %.1f%% here / %s there, %s %u/s, video %u kbps here, %u there\n",
                s->is_host ? "friend" : "host", s->peer_str, s->have_rtt ? s->rtt : -1.0f, lp, there,
                s->is_host ? "input" : "sent", s->is_host ? s->in_count / 10u : CS_INPUT_HZ,
                s->kbps_local, s->kbps_peer);
        s->in_count = 0;
    }
}

static void run_actions(cs_t* s, cs_actions* a)
{
    if (a->nsamples && s->sample_cb)
        for (int i = 0; i < a->nsamples; i++) s->sample_cb(s->sample_user, a->sseq[i], &a->ssmp[i]);
    if (a->pad_feed && s->sink) s->sink(s->sink_user, 1, &a->feed);
    if (a->pad_clear && s->sink) { const cs_sample z = cs_neutral(); s->sink(s->sink_user, 0, &z); }
#ifdef COOP_HAVE_VIDEO
    if (!s->o.no_video) {
        if (a->video_stop && s->video_on) {
#ifdef COOP_HAVE_AUDIO
            ca_host_stop();
#endif
            cv_host_stop(); s->video_on = 0;
        }
        if (a->keyframe && s->is_host && s->video_on && !a->video_start) cv_host_request_keyframe();
        if (a->video_start && s->is_host) {
            if (s->video_on) {
#ifdef COOP_HAVE_AUDIO
                ca_host_stop();
#endif
                cv_host_stop(); s->video_on = 0;
            }
            /* the friend's receiver greets the host at session port + 1 (coop_remote.h) */
            cv_host_set_local_port((uint16_t)(s->port < 65535 ? s->port + 1 : s->port));
            const cs_quality* q = cs_quality_preset(a->q);
            cv_set_key(s->key);   /* the friend's NACKs and reports are sealed with the code too */
            const int rc = cv_host_start(a->vip, a->vport, q->width, q->height, q->fps, q->kbps);
            s->video_on = rc == 0;
            fprintf(stderr, "[coop session] video to %s:%u %dx%d@%d %d kbps: %s\n", a->vip, a->vport,
                    q->width, q->height, q->fps, q->kbps, rc == 0 ? "started" : "FAILED");
#ifdef COOP_HAVE_AUDIO
            /* the game's sound rides on the video's socket (coop_audio.h) */
            if (rc == 0) ca_host_start();
#endif
        }
    }
#else
    if (a->video_start && s->is_host && !s->o.no_video) {
        static int said;
        if (!said) { said = 1; fprintf(stderr, "[coop session] this build has no coop_video.c: the friend gets input only, no picture\n"); }
    }
#endif
}

static void* thread_main(void* arg);
static int join_connect(cs_t* s);

/* join, lost for CS_REBIND_MS: a fresh socket and the name resolved again (Wi-Fi changed, the
 * VPN came back with another route, a DNS name moved). Out of mu; the thread's own socket. */
static void join_rebind(cs_t* s)
{
    pthread_mutex_lock(&s->mu);
    if (s->sock != CS_BAD) sock_close(s->sock);
    s->sock = CS_BAD;
    s->have_peer = 0;
    pthread_mutex_unlock(&s->mu);
    if (join_connect(s) != 0) {
        fprintf(stderr, "[coop session] still no way to %s: %s (trying again)\n", s->target, s->err);
        return;
    }
    pthread_mutex_lock(&s->mu);
    s->ct.rebinds++;
    s->err[0] = 0;
    send_hello_locked(s);
    pthread_mutex_unlock(&s->mu);
}

/* join: resolve and open the socket, on the session thread (DNS may take seconds). */
static int join_connect(cs_t* s)
{
    char host[256]; uint16_t port;
    if (cs_parse_addr(s->target, host, sizeof host, &port, s->def_port) != 0) {
        set_err(s, "Endereço inválido: \"%s\". Use ip, ip:porta ou [ipv6]:porta.%s", s->target, NULL);
        return -1;
    }
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_DGRAM; hints.ai_protocol = IPPROTO_UDP;
    char ps[8]; snprintf(ps, sizeof ps, "%u", port);
    if (getaddrinfo(host, ps, &hints, &res) != 0 || !res) {
        set_err(s, "Não achei o endereço \"%s\".%s", host, NULL);
        return -1;
    }
    cs_sock sk = CS_BAD;
    struct addrinfo* use = NULL;
    for (struct addrinfo* r = res; r && sk == CS_BAD; r = r->ai_next) {
        sk = socket(r->ai_family, SOCK_DGRAM, IPPROTO_UDP);
        if (sk != CS_BAD) use = r;
    }
    if (sk == CS_BAD || !use || use->ai_addrlen > sizeof s->peer) {
        if (sk != CS_BAD) sock_close(sk);
        freeaddrinfo(res);
        set_err(s, "Não deu para abrir um socket UDP.%s%s", NULL, NULL);
        return -1;
    }
    sock_nonblock(sk);
    pthread_mutex_lock(&s->mu);
    s->sock = sk; s->family = use->ai_family;
    memset(&s->peer, 0, sizeof s->peer);
    memcpy(&s->peer, use->ai_addr, use->ai_addrlen);
    s->peer_len = (cs_socklen)use->ai_addrlen; s->have_peer = 1;
    addr_to_str((const struct sockaddr*)&s->peer, s->peer_ip, sizeof s->peer_ip, s->peer_str, sizeof s->peer_str);
    pthread_mutex_unlock(&s->mu);
    freeaddrinfo(res);
    fprintf(stderr, "[coop session] joining %s -> %s (build %s, video on port %u)\n", s->target, s->peer_str, s->build, s->video_port);
    return 0;
}

static void* thread_main(void* arg)
{
    cs_t* s = arg;
    if (!s->is_host) {
        if (join_connect(s) != 0) {
            fprintf(stderr, "[coop session] %s\n", s->err);
            pthread_mutex_lock(&s->mu); s->end_reason = CR_END_BAD_ADDR; set_state(s, CR_OFF); pthread_mutex_unlock(&s->mu);
            return NULL;
        }
#ifdef COOP_HAVE_VIDEO
        if (!s->o.no_video) {
            /* the host's video socket is its session port + 1 (coop_remote.h); the receiver
             * greets it from there so a NAT on this side lets the picture back in */
            char hv[96];
            const uint16_t hp = ntohs(s->family == AF_INET6 ? ((struct sockaddr_in6*)&s->peer)->sin6_port
                                                           : ((struct sockaddr_in*)&s->peer)->sin_port);
            if (strchr(s->peer_ip, ':')) snprintf(hv, sizeof hv, "[%s]:%u", s->peer_ip, (unsigned)(hp + 1u));
            else snprintf(hv, sizeof hv, "%s:%u", s->peer_ip, (unsigned)(hp + 1u));
            cv_set_key(s->key);
            s->video_on = cv_client_start_to(s->video_port, hv) == 0;
            if (!s->video_on) fprintf(stderr, "[coop session] video receiver on port %u FAILED: input only\n", s->video_port);
#ifdef COOP_HAVE_AUDIO
            /* the host's sound arrives on the video's socket; its clock keeps the two in step */
            if (s->video_on) { ca_set_video_clock(cv_client_video_transit); ca_client_start(); }
#endif
        }
#endif
        pthread_mutex_lock(&s->mu);
        s->t_join = now_ms();
        send_hello_locked(s);
        pthread_mutex_unlock(&s->mu);
    }
    uint8_t buf[512];
    while (!atomic_load(&s->stop)) {
        /* wake for the next send: 120 Hz input (join) / 20 Hz state (host), never longer than 5 ms */
        uint64_t t = now_us();
        long wait_us = 5000;
        pthread_mutex_lock(&s->mu);
        if (s->state == CR_CONNECTED && !(s->o.manual_input && !s->is_host)) {
            const int64_t d = (int64_t)(s->next_tx_us - t);
            if (d < wait_us) wait_us = d < 0 ? 0 : (long)d;
        }
        pthread_mutex_unlock(&s->mu);
        int sel = 0;
        if (s->sock == CS_BAD) {
            /* join between a rebind that failed and the next: nothing to read */
#ifdef _WIN32
            Sleep((DWORD)(wait_us / 1000 + 1));
#else
            struct timespec ts = { 0, wait_us * 1000L };
            nanosleep(&ts, NULL);
#endif
        } else {
            fd_set fs; struct timeval tv = { 0, wait_us };
            FD_ZERO(&fs); FD_SET(s->sock, &fs);
            sel = select((int)s->sock + 1, &fs, NULL, NULL, &tv);
        }
        cs_actions act; memset(&act, 0, sizeof act);
        pthread_mutex_lock(&s->mu);
        if (sel > 0) {
            for (int i = 0; i < 64; i++) {
                struct sockaddr_storage from; cs_socklen fl = (cs_socklen)sizeof from;
                const int r = (int)recvfrom(s->sock, (char*)buf, sizeof buf, 0, (struct sockaddr*)&from, &fl);
                if (r < 0) break;
                rx_one(s, buf, (size_t)r, &from, fl, &act);
                if (atomic_load(&s->stop)) break;
            }
        }
        if (!atomic_load(&s->stop)) tick_locked(s, now_us(), &act);
        if (act.video_start) { snprintf(act.vip, sizeof act.vip, "%s", s->peer_ip); act.vport = s->peer_video_port; act.q = s->quality; }
        pthread_mutex_unlock(&s->mu);
        run_actions(s, &act);
        if (act.rebind && !s->is_host) join_rebind(s);
#ifdef COOP_HAVE_VIDEO
        /* the video's own measured rate, once a second, into the overlay and the next packets
         * (host: with the adaptive target, which STATE carries to the friend) */
        { static __thread uint32_t t_kbps;
          const uint32_t nm = now_ms();
          if (s->video_on && nm - t_kbps >= 1000u) {
              t_kbps = nm;
              cv_stats vs; memset(&vs, 0, sizeof vs);
              cv_get_stats(&vs);
              if (vs.running) cs_report_video_kbps(s, vs.kbps);
              if (vs.running && s->is_host) {
                  int au = 0;
#ifdef COOP_HAVE_AUDIO
                  ca_stats as; ca_get_stats(&as); au = as.running;
#endif
                  cs_report_video_rate(s, vs.target_kbps, vs.max_kbps, au);
              }
          } }
#endif
    }
    /* the end: say so (unless the peer did), stop the video, give the pad back */
    cs_actions fin; memset(&fin, 0, sizeof fin);
    pthread_mutex_lock(&s->mu);
    const int ended_by_peer = atomic_load(&s->stop) == 2;
    if (!ended_by_peer && s->have_peer && (s->state == CR_CONNECTED || s->state == CR_LOST || (!s->is_host && s->state == CR_JOINING)))
        send_bye_locked(s, CS_BYE_USER);
    if (s->is_host) { fin.video_stop = 1; if (s->have_peer) fin.pad_clear = 1; }
    pthread_mutex_unlock(&s->mu);
    run_actions(s, &fin);
#ifdef COOP_HAVE_VIDEO
    if (!s->is_host && !s->o.no_video && s->video_on) {
#ifdef COOP_HAVE_AUDIO
        ca_client_stop();
#endif
        cv_client_stop(); s->video_on = 0;
    }
#endif
    return NULL;
}

static cs_t* alloc_cs(const cs_opts* o)
{
    cs_t* s = calloc(1, sizeof *s);
    if (!s) return NULL;
    if (o) s->o = *o;
    snprintf(s->build, sizeof s->build, "%s", s->o.build && *s->o.build ? s->o.build : cs_build_id());
    s->o.build = NULL;
    cauth_key_from_code(s->o.code, s->key);   /* PBKDF2: tens of ms, once per code */
    s->o.code = NULL;
    s->sock = CS_BAD;
    s->rtt = -1.0f;
    s->peer_loss = 255;
    s->quality = s->o.quality < 0 ? 0 : s->o.quality >= CS_QUALITY_N ? CS_QUALITY_N - 1 : s->o.quality;
    s->o.quality = s->quality;
    s->pad = cs_neutral();
    s->cur = s->pad;
    atomic_init(&s->stop, 0);
    if (pthread_mutex_init(&s->mu, NULL) != 0) { free(s); return NULL; }
    if (!net_up()) { pthread_mutex_destroy(&s->mu); free(s); return NULL; }
    s->net_ref = 1;
    return s;
}

static void free_cs(cs_t* s)
{
    if (s->sock != CS_BAD) sock_close(s->sock);
    if (s->net_ref) net_down();
    pthread_mutex_destroy(&s->mu);
    free(s);
}

cs_t* cs_open_host(uint16_t port, const cs_opts* o, char* err, size_t errn)
{
    if (err && errn) err[0] = 0;
    /* the video goes out on port + 1 */
    if (!port || port > 65534) { if (err) snprintf(err, errn, "Porta inválida (1024 a 65534)."); return NULL; }
    cs_t* s = alloc_cs(o);
    if (!s) { if (err) snprintf(err, errn, "Sem memória."); return NULL; }
    s->is_host = 1; s->port = port;
    const char* how = "IPv6+IPv4";
    cs_sock sk = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    int bound = 0;
    if (sk != CS_BAD) {
        int off = 0;
        setsockopt(sk, IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&off, sizeof off);
        struct sockaddr_in6 a; memset(&a, 0, sizeof a);
        a.sin6_family = AF_INET6; a.sin6_port = htons(port); a.sin6_addr = in6addr_any;
        if (bind(sk, (struct sockaddr*)&a, sizeof a) == 0) { bound = 1; s->family = AF_INET6; }
        else { sock_close(sk); sk = CS_BAD; }
    }
    if (!bound) {   /* no IPv6 stack, or IPv6 off: IPv4 alone */
        how = "IPv4";
        sk = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sk != CS_BAD) {
            struct sockaddr_in a; memset(&a, 0, sizeof a);
            a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = htonl(INADDR_ANY);
            if (bind(sk, (struct sockaddr*)&a, sizeof a) == 0) { bound = 1; s->family = AF_INET; }
            else { sock_close(sk); sk = CS_BAD; }
        }
    }
    if (!bound) {
        if (err) snprintf(err, errn, "A porta UDP %u está ocupada (outro programa, ou o jogo já está hospedando).", port);
        free_cs(s);
        return NULL;
    }
    s->sock = sk;
    sock_nonblock(sk);
    s->state = CR_HOSTING; s->t_state = now_ms();
    if (pthread_create(&s->th, NULL, thread_main, s) != 0) {
        if (err) snprintf(err, errn, "Não deu para criar a thread da sessão.");
        free_cs(s);
        return NULL;
    }
    s->th_run = 1;
    fprintf(stderr, "[coop session] hosting on UDP %u (%s), build %s, video preset %s%s\n", port, how, s->build,
            cs_quality_preset(s->quality)->name, s->o.any_build ? ", any build accepted" : "");
    return s;
}

cs_t* cs_open_join(const char* addr, uint16_t def_port, const cs_opts* o)
{
    cs_t* s = alloc_cs(o);
    if (!s) return NULL;
    s->is_host = 0;
    snprintf(s->target, sizeof s->target, "%s", addr ? addr : "");
    snprintf(s->peer_str, sizeof s->peer_str, "%.63s", s->target);
    s->def_port = def_port && def_port < 65535 ? def_port : CR_DEFAULT_PORT;
    s->video_port = s->o.video_port ? s->o.video_port : (uint16_t)(s->def_port + 1);
    if (cauth_random(&s->nonce, sizeof s->nonce) || !s->nonce) s->nonce = rand32();
    s->state = CR_JOINING; s->t_state = now_ms();
    if (pthread_create(&s->th, NULL, thread_main, s) != 0) { free_cs(s); return NULL; }
    s->th_run = 1;
    return s;
}

void cs_close(cs_t* s)
{
    if (!s) return;
    if (!atomic_load(&s->stop)) atomic_store(&s->stop, 1);
    if (s->th_run) pthread_join(s->th, NULL);
    free_cs(s);
}

void cs_status(cs_t* s, cr_status* out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->rtt_ms = -1;
    if (!s) return;
    pthread_mutex_lock(&s->mu);
    out->state = s->state;
    out->is_host = s->is_host;
    out->rtt_ms = s->have_rtt && (s->state == CR_CONNECTED) ? (int)(s->rtt + 0.5f) : -1;
    const float here = loss_pct(&s->loss);
    const float there = s->peer_loss == 255 ? 0.0f : (float)s->peer_loss;
    out->loss_pct = here > there ? here : there;
    out->video_kbps = s->kbps_local ? s->kbps_local : s->kbps_peer;
    out->video_target_kbps = s->rate_target;
    out->video_max_kbps = s->rate_max;
    out->audio_on = s->is_host ? s->audio_on : s->peer_audio;
    { const uint32_t nm = now_ms();
      out->silent_ms = s->last_rx && (s->state == CR_CONNECTED || s->state == CR_LOST) ? (int)(nm - s->last_rx) : -1; }
    if (s->is_host && !s->have_peer) out->peer[0] = 0;
    else snprintf(out->peer, sizeof out->peer, "%s", s->peer_str);
    pthread_mutex_unlock(&s->mu);
}

void cs_error(cs_t* s, char* out, size_t n)
{
    if (!out || !n) return;
    out[0] = 0;
    if (!s) return;
    pthread_mutex_lock(&s->mu);
    snprintf(out, n, "%s", s->err);
    pthread_mutex_unlock(&s->mu);
}

void cs_pad(cs_t* s, const cs_sample* p)
{
    if (!s || !p) return;
    pthread_mutex_lock(&s->mu);
    s->pad = *p; s->pad_acc |= p->buttons; s->have_pad = 1;
    pthread_mutex_unlock(&s->mu);
}

int cs_send_sample(cs_t* s, const cs_sample* p)
{
    if (!s || !p || s->is_host) return -1;
    pthread_mutex_lock(&s->mu);
    const int ok = s->state == CR_CONNECTED;
    if (ok) { push_sample_locked(s, p); send_input_locked(s); }
    pthread_mutex_unlock(&s->mu);
    return ok ? 0 : -1;
}

void cs_set_pad_sink(cs_t* s, cs_pad_sink fn, void* user)
{
    if (!s) return;
    pthread_mutex_lock(&s->mu); s->sink = fn; s->sink_user = user; pthread_mutex_unlock(&s->mu);
}
void cs_set_sample_cb(cs_t* s, cs_sample_fn fn, void* user)
{
    if (!s) return;
    pthread_mutex_lock(&s->mu); s->sample_cb = fn; s->sample_user = user; pthread_mutex_unlock(&s->mu);
}
void cs_set_drop(cs_t* s, cs_drop_fn fn, void* user)
{
    if (!s) return;
    pthread_mutex_lock(&s->mu); s->drop = fn; s->drop_user = user; pthread_mutex_unlock(&s->mu);
}
void cs_set_quality(cs_t* s, int q)
{
    if (!s) return;
    q = q < 0 ? 0 : q >= CS_QUALITY_N ? CS_QUALITY_N - 1 : q;
    pthread_mutex_lock(&s->mu);
    s->o.quality = q;
    if (s->is_host) {
        const int eff = s->have_peer && s->peer_want_q < q ? s->peer_want_q : q;
        if (eff != s->quality) { s->quality = eff; if (s->state == CR_CONNECTED) s->video_restart = 1; }
    } else s->quality = q;   /* asked for in the next INPUT */
    pthread_mutex_unlock(&s->mu);
}
void cs_set_split(cs_t* s, int on)
{
    if (!s) return;
    pthread_mutex_lock(&s->mu); s->o.split = on != 0; pthread_mutex_unlock(&s->mu);
}
void cs_report_video_kbps(cs_t* s, uint32_t kbps)
{
    if (!s) return;
    pthread_mutex_lock(&s->mu); s->kbps_local = kbps; pthread_mutex_unlock(&s->mu);
}
size_t cs_test_last_hello(cs_t* s, uint8_t* out, size_t cap)
{
    if (!s || !out) return 0;
    pthread_mutex_lock(&s->mu);
    const size_t n = s->last_tx_n <= cap ? s->last_tx_n : 0;
    if (n) memcpy(out, s->last_tx, n);
    pthread_mutex_unlock(&s->mu);
    return n;
}

void cs_report_video_rate(cs_t* s, uint32_t target_kbps, uint32_t max_kbps, int audio_on)
{
    if (!s) return;
    pthread_mutex_lock(&s->mu);
    s->rate_target = target_kbps; s->rate_max = max_kbps; s->audio_on = audio_on != 0;
    pthread_mutex_unlock(&s->mu);
}
void cs_get_counters(cs_t* s, cs_counters* out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!s) return;
    pthread_mutex_lock(&s->mu);
    *out = s->ct;
    out->quality = s->quality;
    out->peer_split = s->peer_split;
    pthread_mutex_unlock(&s->mu);
}

/* ---- this machine's addresses ---------------------------------------------------------- */
/* The source address the system would use toward `dst`: a UDP connect sends nothing. */
static int route_src(int fam, const char* dst, char* out, size_t n)
{
    cs_sock sk = socket(fam, SOCK_DGRAM, IPPROTO_UDP);
    if (sk == CS_BAD) return -1;
    struct sockaddr_storage a; memset(&a, 0, sizeof a);
    cs_socklen al;
    if (fam == AF_INET) {
        struct sockaddr_in* v = (struct sockaddr_in*)&a;
        v->sin_family = AF_INET; v->sin_port = htons(53);
        if (inet_pton(AF_INET, dst, &v->sin_addr) != 1) { sock_close(sk); return -1; }
        al = sizeof *v;
    } else {
        struct sockaddr_in6* v = (struct sockaddr_in6*)&a;
        v->sin6_family = AF_INET6; v->sin6_port = htons(53);
        if (inet_pton(AF_INET6, dst, &v->sin6_addr) != 1) { sock_close(sk); return -1; }
        al = sizeof *v;
    }
    int rc = -1;
    if (connect(sk, (struct sockaddr*)&a, al) == 0) {
        struct sockaddr_storage me; cs_socklen ml = (cs_socklen)sizeof me;
        if (getsockname(sk, (struct sockaddr*)&me, &ml) == 0) {
            addr_to_str((struct sockaddr*)&me, out, n, NULL, 0);
            rc = (!strcmp(out, "0.0.0.0") || !strcmp(out, "::") || !strcmp(out, "?")) ? -1 : 0;
        }
    }
    sock_close(sk);
    return rc;
}

int cs_local_addrs(char out[][96], int cap)
{
    if (!net_up()) return 0;
    int n = 0;
    char ip[64], seen[4][64];
    int ns = 0;
    static const struct { int fam; const char* dst; const char* label; } k[] = {
        { AF_INET,  "100.100.100.100",      "Tailscale" },     /* the tailnet's own resolver */
        { AF_INET6, "fd7a:115c:a1e0::53",   "Tailscale IPv6" },
        { AF_INET,  "8.8.8.8",              "Rede local" },
        { AF_INET6, "2001:4860:4860::8888", "IPv6 público" },
    };
    for (unsigned i = 0; i < sizeof k / sizeof k[0] && n < cap; i++) {
        if (route_src(k[i].fam, k[i].dst, ip, sizeof ip) != 0) continue;
        int dup = 0;
        for (int j = 0; j < ns; j++) if (!strcmp(seen[j], ip)) dup = 1;
        if (dup) continue;
        /* a Tailscale address is 100.64.0.0/10 or fd7a:115c:a1e0::/48; anything else under that label is not */
        const int ts4 = !strncmp(ip, "100.", 4) && atoi(ip + 4) >= 64 && atoi(ip + 4) <= 127;
        const int ts6 = !strncmp(ip, "fd7a:115c:a1e0:", 15);
        const char* label = k[i].label;
        if (i == 0 && !ts4) continue;
        if (i == 1 && !ts6) continue;
        if (i == 2 && ts4) label = "Tailscale";
        if (i == 3 && ts6) continue;
        snprintf(seen[ns++], sizeof seen[0], "%s", ip);
        if (strchr(ip, ':')) snprintf(out[n++], 96, "%s|[%s]", label, ip);
        else snprintf(out[n++], 96, "%s|%s", label, ip);
    }
    net_down();
    return n;
}

/* ---- the process's session --------------------------------------------------------------- */
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static cs_t* g_cs;
static char g_err[200];
static cs_pad_sink g_sink; static void* g_sink_user;
static int g_quality = 1, g_split, g_overlay_video;
static uint16_t g_video_port;
static char g_code[32];
static int g_end;

/* Under g_mu: the old session ends (and its error is kept). */
static int end_of(cs_t* s)
{
    pthread_mutex_lock(&s->mu); const int e = s->end_reason; pthread_mutex_unlock(&s->mu);
    return e;
}

static void close_locked(void)
{
    if (!g_cs) return;
    char e[200]; cs_error(g_cs, e, sizeof e);
    if (e[0]) snprintf(g_err, sizeof g_err, "%s", e);
    g_end = end_of(g_cs);
    cs_close(g_cs);
    g_cs = NULL;
}

static cs_opts make_opts(void)
{
    cs_opts o; memset(&o, 0, sizeof o);
    o.quality = g_quality; o.split = g_split; o.video_port = g_video_port;
    o.code = g_code;
    const char* a = getenv("PS3RECOMP_COOP_ANY_BUILD");
    o.any_build = a && a[0] == '1';
    const char* v = getenv("PS3RECOMP_COOP_VIDEO_PORT");
    if (v && atoi(v) > 0 && atoi(v) < 65536) o.video_port = (uint16_t)atoi(v);
    return o;
}

void cr_host(uint16_t port)
{
    pthread_mutex_lock(&g_mu);
    close_locked();
    g_err[0] = 0;
    g_end = CR_END_NONE;
    cs_opts o = make_opts();
    char err[200];
    g_cs = cs_open_host(port ? port : CR_DEFAULT_PORT, &o, err, sizeof err);
    if (!g_cs) { snprintf(g_err, sizeof g_err, "%s", err); fprintf(stderr, "[coop session] cannot host: %s\n", err); }
    else cs_set_pad_sink(g_cs, g_sink, g_sink_user);
    pthread_mutex_unlock(&g_mu);
}

void cr_set_code(const char* code)
{
    pthread_mutex_lock(&g_mu);
    snprintf(g_code, sizeof g_code, "%s", code ? code : "");
    pthread_mutex_unlock(&g_mu);
}

void cr_join(const char* host_addr_in)
{
    /* "addr#CODE": what the host's Copiar puts on the clipboard */
    char addr_buf[256];
    snprintf(addr_buf, sizeof addr_buf, "%s", host_addr_in ? host_addr_in : "");
    char* hash = strchr(addr_buf, '#');
    if (hash) { *hash = 0; cr_set_code(hash + 1); }
    const char* host_addr = addr_buf;
    pthread_mutex_lock(&g_mu);
    close_locked();
    g_err[0] = 0;
    g_end = CR_END_NONE;
    cs_opts o = make_opts();
    char h[256]; uint16_t p = CR_DEFAULT_PORT;
    if (!o.video_port && host_addr && cs_parse_addr(host_addr, h, sizeof h, &p, CR_DEFAULT_PORT) == 0)
        o.video_port = (uint16_t)(p == 65535 ? 65534 : p + 1);
    g_cs = cs_open_join(host_addr, CR_DEFAULT_PORT, &o);
    if (!g_cs) snprintf(g_err, sizeof g_err, "Não deu para começar a sessão.");
    pthread_mutex_unlock(&g_mu);
}

void cr_disconnect(void)
{
    pthread_mutex_lock(&g_mu);
    close_locked();
    g_err[0] = 0;
    g_end = CR_END_USER;
    pthread_mutex_unlock(&g_mu);
}

void cr_get_status(cr_status* out)
{
    pthread_mutex_lock(&g_mu);
    cs_status(g_cs, out);
    /* a session that ended by itself (refused, the host left, no answer): its error, then off */
    if (g_cs && out->state == CR_OFF) {
        char e[200]; cs_error(g_cs, e, sizeof e);
        if (e[0]) snprintf(g_err, sizeof g_err, "%s", e);
        g_end = end_of(g_cs);
        cs_close(g_cs);
        g_cs = NULL;
    }
    pthread_mutex_unlock(&g_mu);
}

int cr_last_end(void)
{
    pthread_mutex_lock(&g_mu);
    const int e = g_cs ? CR_END_NONE : g_end;
    pthread_mutex_unlock(&g_mu);
    return e;
}

void cr_last_error(char* out, size_t n)
{
    if (!out || !n) return;
    pthread_mutex_lock(&g_mu);
    out[0] = 0;
    if (g_cs) cs_error(g_cs, out, n);
    if (!out[0]) snprintf(out, n, "%s", g_err);
    pthread_mutex_unlock(&g_mu);
}

void cr_set_pad_sink(cs_pad_sink fn, void* user)
{
    pthread_mutex_lock(&g_mu);
    g_sink = fn; g_sink_user = user;
    if (g_cs) cs_set_pad_sink(g_cs, fn, user);
    pthread_mutex_unlock(&g_mu);
}

void cr_set_opts(int quality, int split, int overlay_in_video, uint16_t video_port)
{
    pthread_mutex_lock(&g_mu);
    g_quality = quality < 0 ? 0 : quality >= CS_QUALITY_N ? CS_QUALITY_N - 1 : quality;
    g_split = split != 0; g_overlay_video = overlay_in_video != 0; g_video_port = video_port;
    if (g_cs) { cs_set_quality(g_cs, g_quality); cs_set_split(g_cs, g_split); }
    pthread_mutex_unlock(&g_mu);
}

void cr_set_quality(int q)
{
    pthread_mutex_lock(&g_mu);
    g_quality = q < 0 ? 0 : q >= CS_QUALITY_N ? CS_QUALITY_N - 1 : q;
    if (g_cs) cs_set_quality(g_cs, g_quality);
    pthread_mutex_unlock(&g_mu);
}

int cr_quality(void)
{
    pthread_mutex_lock(&g_mu);
    int q = g_quality;
    if (g_cs) { cs_counters c; cs_get_counters(g_cs, &c); q = c.quality; }
    pthread_mutex_unlock(&g_mu);
    return q;
}

int cr_peer_split(void)
{
    pthread_mutex_lock(&g_mu);
    int v = 0;
    if (g_cs) { cs_counters c; cs_get_counters(g_cs, &c); v = c.peer_split; }
    pthread_mutex_unlock(&g_mu);
    return v;
}

void cr_client_pad(const cs_sample* p)
{
    pthread_mutex_lock(&g_mu);
    if (g_cs) cs_pad(g_cs, p);
    pthread_mutex_unlock(&g_mu);
}

void cr_report_video_kbps(uint32_t kbps)
{
    /* coop_video may call this from inside cv_host_start/stop, which the session thread runs
     * while cr_disconnect holds g_mu and waits for that thread: never block on g_mu here. */
    if (pthread_mutex_trylock(&g_mu) != 0) return;
    if (g_cs) cs_report_video_kbps(g_cs, kbps);
    pthread_mutex_unlock(&g_mu);
}

int cr_overlay_in_video(void) { return g_overlay_video; }

const char* cr_state_name(cr_state st);
const char* cr_state_name(cr_state st) { return state_name(st); }
