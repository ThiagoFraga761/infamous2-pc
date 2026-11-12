/* coop_net.c - see coop_net.h. C gnu11, IPv4 UDP, pthreads, libm. */
#ifndef _WIN32
#  ifndef _GNU_SOURCE
#    define _GNU_SOURCE
#  endif
#endif
#include "coop_net.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
typedef SOCKET net_sock;
#  define NET_BAD_SOCK INVALID_SOCKET
static void sock_close(net_sock s) { closesocket(s); }
static void sleep_ms(unsigned ms) { Sleep(ms); }
static int sock_nonblock(net_sock s) { u_long on = 1; return ioctlsocket(s, FIONBIO, &on); }
static int net_init(void) { WSADATA w; return WSAStartup(MAKEWORD(2, 2), &w) == 0; }
static void net_fini(void) { WSACleanup(); }
#else
#  include <arpa/inet.h>
#  include <fcntl.h>
#  include <netinet/in.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <unistd.h>
typedef int net_sock;
#  define NET_BAD_SOCK (-1)
static void sock_close(net_sock s) { close(s); }
static void sleep_ms(unsigned ms) { struct timespec t = { 0, (long)ms * 1000000L }; nanosleep(&t, NULL); }
static int sock_nonblock(net_sock s) { int f = fcntl(s, F_GETFL, 0); return f < 0 ? -1 : fcntl(s, F_SETFL, f | O_NONBLOCK); }
static int net_init(void) { return 1; }
static void net_fini(void) {}
#endif

#define RING 64
#define MIN_SEND_US (1000000u / COOP_NET_MAX_SEND_HZ)
#define RESYNC_GAP  100000 /* seq jump treated as a restarted sender, not as loss */

/* ---- clock ---------------------------------------------------------------- */
static uint64_t now_us(void) {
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
uint32_t coop_net_now_ms(void) { return (uint32_t)(now_us() / 1000u); }

/* ---- wire format ---------------------------------------------------------- */
static void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t* p, uint32_t v) { put16(p, (uint16_t)v); put16(p + 2, (uint16_t)(v >> 16)); }
static void putf(uint8_t* p, float f) { uint32_t u; memcpy(&u, &f, 4); put32(p, u); }
static uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t get32(const uint8_t* p) { return (uint32_t)get16(p) | ((uint32_t)get16(p + 2) << 16); }
static float getf(const uint8_t* p) { uint32_t u = get32(p); float f; memcpy(&f, &u, 4); return f; }

static uint16_t fletcher16(const uint8_t* p, size_t n) {
    uint32_t a = 0, b = 0;
    for (size_t i = 0; i < n; i++) { a = (a + p[i]) % 255u; b = (b + a) % 255u; }
    return (uint16_t)((b << 8) | a);
}

static int state_finite(const coop_state* s) {
    return isfinite(s->x) && isfinite(s->y) && isfinite(s->z) && isfinite(s->vx) &&
           isfinite(s->vy) && isfinite(s->vz) && isfinite(s->heading) && isfinite(s->cam_yaw);
}

/* radians <-> u16 turns (2*pi/65536 per step, wraps) */
static uint16_t yaw_q(float a) {
    double t = (double)a / 6.283185307179586;
    t -= floor(t);
    return (uint16_t)((uint32_t)lround(t * 65536.0) & 0xFFFFu);
}
static float yaw_dq(uint16_t q) {
    float a = (float)((double)q * (6.283185307179586 / 65536.0));
    return a > 3.14159265f ? a - 6.28318531f : a;
}

int coop_net_pkt_encode(uint8_t out[COOP_NET_PKT_SIZE], const coop_net_hdr* h, const coop_state* s) {
    int nostate = (h->kind & COOP_NET_K_NOSTATE) != 0;
    if (!nostate && (!s || !state_finite(s))) return COOP_NET_E_NAN;
    memset(out, 0, COOP_NET_PKT_SIZE);
    put32(out + 0, COOP_NET_MAGIC);
    out[4] = (uint8_t)COOP_NET_VERSION;
    out[5] = h->kind;
    put16(out + 6, h->echo_delay_ms);
    put32(out + 8, h->seq);
    put32(out + 12, h->ts_ms);
    put32(out + 16, h->echo_ts_ms);
    if (!nostate) {
        putf(out + 20, s->x);  putf(out + 24, s->y);  putf(out + 28, s->z);
        putf(out + 32, s->vx); putf(out + 36, s->vy); putf(out + 40, s->vz);
        putf(out + 44, s->heading);
        out[48] = (uint8_t)s->stick_x; out[49] = (uint8_t)s->stick_y;
        put16(out + 50, s->buttons);
        put16(out + 52, s->anim_clip);
        put16(out + 54, s->anim_time_ms);
        out[56] = s->flags;
        put32(out + 58, s->hero_id);
        out[62] = (uint8_t)s->rstick_x; out[63] = (uint8_t)s->rstick_y;
        put16(out + 64, yaw_q(s->cam_yaw));
        put16(out + 66, s->input_seq);
    }
    put16(out + 70, fletcher16(out, 70));
    return 0;
}

int coop_net_pkt_decode(const uint8_t* in, size_t len, coop_net_hdr* h, coop_state* s) {
    if (len != COOP_NET_PKT_SIZE) return COOP_NET_E_SIZE;
    if (get32(in) != COOP_NET_MAGIC) return COOP_NET_E_MAGIC;
    if (in[4] != COOP_NET_VERSION) return COOP_NET_E_VERSION;
    if (get16(in + 70) != fletcher16(in, 70)) return COOP_NET_E_CSUM;
    h->kind = in[5];
    h->echo_delay_ms = get16(in + 6);
    h->seq = get32(in + 8);
    h->ts_ms = get32(in + 12);
    h->echo_ts_ms = get32(in + 16);
    memset(s, 0, sizeof *s);
    if (h->kind & COOP_NET_K_NOSTATE) return 0;
    s->x = getf(in + 20);  s->y = getf(in + 24);  s->z = getf(in + 28);
    s->vx = getf(in + 32); s->vy = getf(in + 36); s->vz = getf(in + 40);
    s->heading = getf(in + 44);
    s->stick_x = (int8_t)in[48]; s->stick_y = (int8_t)in[49];
    s->buttons = get16(in + 50);
    s->anim_clip = get16(in + 52);
    s->anim_time_ms = get16(in + 54);
    s->flags = in[56];
    s->hero_id = get32(in + 58);
    s->rstick_x = (int8_t)in[62]; s->rstick_y = (int8_t)in[63];
    s->cam_yaw = yaw_dq(get16(in + 64));
    s->input_seq = get16(in + 66);
    return state_finite(s) ? 0 : COOP_NET_E_NAN;
}

/* ---- endpoint ------------------------------------------------------------- */
typedef struct { int64_t ts; coop_state s; } snap_t;

struct coop_net {
    pthread_mutex_t mu;
    net_sock sock;
    int sock_open, net_ref;
    int has_dest;
    struct sockaddr_in dest;
    atomic_int stop;
    pthread_t th_tx, th_rx;
    int tx_run, rx_run;

    /* tx (under mu) */
    coop_state pub;
    uint32_t pub_ts;
    int have_pub, dirty;
    uint32_t seq;
    uint64_t last_send_us;
    uint32_t peer_ts, peer_arr;     /* last peer timestamp + our arrival, for the echo */
    int have_peer;

    /* rx (under mu) */
    int have_rx;
    uint32_t last_seq, last_ts32;
    int64_t last_ts64, last_arr64;
    double offset;                   /* arrival - sender ts, tracked downward */
    snap_t ring[RING];
    int head, count;
    uint16_t btn_acc;                /* OR of the buttons accepted since the last latest() */
    coop_net_stat_t st;

#ifdef COOP_NET_TEST
    coop_net_drop_fn drop;
    void* drop_user;
#endif
};

static void ring_clear(coop_net_t* n) { n->head = n->count = 0; }
static void ring_push(coop_net_t* n, int64_t ts, const coop_state* s) {
    int idx;
    if (n->count == RING) { n->head = (n->head + 1) % RING; n->count--; }
    idx = (n->head + n->count) % RING;
    n->ring[idx].ts = ts; n->ring[idx].s = *s;
    n->count++;
}
static const snap_t* ring_at(const coop_net_t* n, int i) { return &n->ring[(n->head + i) % RING]; }

static void rx_packet(coop_net_t* n, const uint8_t* buf, size_t len, uint32_t arr32) {
    coop_net_hdr h; coop_state s;
    int64_t arr64, ts64;
    int rc = coop_net_pkt_decode(buf, len, &h, &s);
    pthread_mutex_lock(&n->mu);
    if (rc != 0) { n->st.rejected++; goto out; }

    arr64 = n->have_rx ? n->last_arr64 + (int32_t)(arr32 - (uint32_t)n->last_arr64) : (int64_t)arr32;
    if (n->have_rx) {
        int32_t d = (int32_t)(h.seq - n->last_seq);
        int32_t dts = (int32_t)(h.ts_ms - n->last_ts32);
        int silent = (arr64 - n->last_arr64) > (int64_t)COOP_NET_SILENCE_MS;
        if (silent && (d <= 0 || dts < 0 || d > RESYNC_GAP)) {
            ring_clear(n);               /* sender restarted */
            n->have_rx = 0;
        } else if (d <= 0) {
            n->st.out_of_order++;
            if (d < 0 && n->st.lost > 0) n->st.lost--;  /* it was late, not lost */
            goto out;
        } else if (d > RESYNC_GAP) {
            ring_clear(n);
            n->have_rx = 0;
        } else if (d > 1) {
            n->st.lost += (uint64_t)(d - 1);
        }
    }
    if (!n->have_rx) {
        ts64 = h.ts_ms;
        n->offset = (double)(arr64 - ts64);
        n->have_rx = 1;
    } else {
        int32_t dts = (int32_t)(h.ts_ms - n->last_ts32);
        double off, creep;
        if (dts < 0) dts = 0;            /* sender clock never runs backwards inside a stream */
        ts64 = n->last_ts64 + dts;
        off = (double)(arr64 - ts64);
        creep = (double)(arr64 - n->last_arr64) * 0.001; /* allow 1 ms/s of drift upward */
        if (off < n->offset) n->offset = off;
        else n->offset += (off - n->offset < creep) ? (off - n->offset) : creep;
    }
    n->last_seq = h.seq; n->last_ts32 = h.ts_ms;
    n->last_ts64 = ts64; n->last_arr64 = arr64;
    n->st.received++;
    n->peer_ts = h.ts_ms; n->peer_arr = arr32; n->have_peer = 1;

    if (h.kind & COOP_NET_K_ECHO) {
        int32_t rtt = (int32_t)(arr32 - h.echo_ts_ms) - (int32_t)h.echo_delay_ms;
        if (rtt >= 0 && rtt < 10000)
            n->st.rtt_ms = n->st.rtt_ms < 0 ? rtt : n->st.rtt_ms + (rtt - n->st.rtt_ms) / 8;
    }
    if (!(h.kind & COOP_NET_K_NOSTATE)) { ring_push(n, ts64, &s); n->btn_acc |= s.buttons; }
out:
    pthread_mutex_unlock(&n->mu);
}

static void* rx_main(void* arg) {
    coop_net_t* n = arg;
    uint8_t buf[2048];
    while (!atomic_load(&n->stop)) {
        fd_set fs; struct timeval tv = { 0, 50000 };
        FD_ZERO(&fs); FD_SET(n->sock, &fs);
        if (select((int)n->sock + 1, &fs, NULL, NULL, &tv) <= 0) continue;
        for (int i = 0; i < 64; i++) {
            int r = (int)recvfrom(n->sock, (char*)buf, sizeof buf, 0, NULL, NULL);
            if (r < 0) break;
            rx_packet(n, buf, (size_t)r, coop_net_now_ms());
        }
    }
    return NULL;
}

static void send_pkt(coop_net_t* n, const uint8_t* pkt, uint32_t seq) {
#ifdef COOP_NET_TEST
    if (n->drop && n->drop(n->drop_user, seq)) { pthread_mutex_lock(&n->mu); n->st.sent++; pthread_mutex_unlock(&n->mu); return; }
#else
    (void)seq;
#endif
    if (sendto(n->sock, (const char*)pkt, COOP_NET_PKT_SIZE, 0, (const struct sockaddr*)&n->dest, sizeof n->dest) == (int)COOP_NET_PKT_SIZE) {
        pthread_mutex_lock(&n->mu); n->st.sent++; pthread_mutex_unlock(&n->mu);
    }
}

static void* tx_main(void* arg) {
    coop_net_t* n = arg;
    while (!atomic_load(&n->stop)) {
        uint64_t t = now_us();
        uint8_t pkt[COOP_NET_PKT_SIZE];
        coop_net_hdr h; coop_state s;
        int go = 0, keep = 0;
        uint32_t seq = 0;

        pthread_mutex_lock(&n->mu);
        if (t - n->last_send_us >= MIN_SEND_US && n->dirty) go = 1;
        else if (t - n->last_send_us >= COOP_NET_KEEPALIVE_MS * 1000u) go = keep = 1;
        if (go) {
            memset(&h, 0, sizeof h);
            h.seq = seq = n->seq++;
            if (keep) {
                h.ts_ms = (uint32_t)(t / 1000u);
                if (n->have_pub) {   /* idle: do not drift, and nothing stays pressed */
                    s = n->pub; s.vx = s.vy = s.vz = 0;
                    s.buttons = 0; s.stick_x = s.stick_y = s.rstick_x = s.rstick_y = 0;
                }
                else { memset(&s, 0, sizeof s); h.kind |= COOP_NET_K_NOSTATE; }
            } else {
                h.ts_ms = n->pub_ts; s = n->pub;
            }
            if (n->have_peer) {
                h.kind |= COOP_NET_K_ECHO;
                h.echo_ts_ms = n->peer_ts;
                { uint32_t dly = (uint32_t)(t / 1000u) - n->peer_arr; h.echo_delay_ms = dly > 65535u ? 65535u : (uint16_t)dly; }
            }
            n->dirty = 0; n->last_send_us = t;
        }
        pthread_mutex_unlock(&n->mu);

        if (go && coop_net_pkt_encode(pkt, &h, &s) == 0) send_pkt(n, pkt, seq);
        sleep_ms(2);
    }
    return NULL;
}

static int parse_addr(const char* str, struct sockaddr_in* out) {
    char ip[64]; const char* c = strrchr(str, ':'); size_t l; long port; char* end;
    if (!c || c == str) return -1;
    l = (size_t)(c - str);
    if (l >= sizeof ip) return -1;
    memcpy(ip, str, l); ip[l] = 0;
    port = strtol(c + 1, &end, 10);
    if (*end || end == c + 1 || port < 1 || port > 65535) return -1;
    memset(out, 0, sizeof *out);
    out->sin_family = AF_INET;
    out->sin_port = htons((uint16_t)port);
#ifdef _WIN32
    { unsigned long a = inet_addr(ip); if (a == INADDR_NONE && strcmp(ip, "255.255.255.255")) return -1; out->sin_addr.s_addr = a; }
#else
    if (inet_pton(AF_INET, ip, &out->sin_addr) != 1) return -1;
#endif
    return 0;
}

static coop_net_t* open_impl(const char* send_ip_port, int recv_port, int offline) {
    coop_net_t* n;
    if (recv_port < 0 || recv_port > 65535) return NULL;
    if (!offline && !send_ip_port && recv_port == 0) return NULL;
    n = calloc(1, sizeof *n);
    if (!n) return NULL;
    n->sock = NET_BAD_SOCK;
    n->st.rtt_ms = -1;
    atomic_init(&n->stop, 0);
    if (pthread_mutex_init(&n->mu, NULL) != 0) { free(n); return NULL; }
    if (offline) return n;

    if (send_ip_port && *send_ip_port) {
        if (parse_addr(send_ip_port, &n->dest) != 0) goto fail;
        n->has_dest = 1;
    }
    if (!net_init()) goto fail;
    n->net_ref = 1;
    n->sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (n->sock == NET_BAD_SOCK) goto fail;
    n->sock_open = 1;
    if (sock_nonblock(n->sock) != 0) goto fail;
    if (recv_port > 0) {
        struct sockaddr_in a; memset(&a, 0, sizeof a);
        a.sin_family = AF_INET; a.sin_port = htons((uint16_t)recv_port); a.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(n->sock, (struct sockaddr*)&a, sizeof a) != 0) goto fail;
        if (pthread_create(&n->th_rx, NULL, rx_main, n) != 0) goto fail;
        n->rx_run = 1;
    }
    if (n->has_dest) {
        n->last_send_us = now_us();
        if (pthread_create(&n->th_tx, NULL, tx_main, n) != 0) goto fail;
        n->tx_run = 1;
    }
    return n;
fail:
    coop_net_close(n);
    return NULL;
}

coop_net_t* coop_net_open(const char* send_ip_port, int recv_port) { return open_impl(send_ip_port, recv_port, 0); }

void coop_net_close(coop_net_t* n) {
    if (!n) return;
    atomic_store(&n->stop, 1);                 /* stop producers, then join, then release */
    if (n->tx_run) pthread_join(n->th_tx, NULL);
    if (n->rx_run) pthread_join(n->th_rx, NULL);
    if (n->sock_open) sock_close(n->sock);
    if (n->net_ref) net_fini();
    pthread_mutex_destroy(&n->mu);
    free(n);
}

void coop_net_publish_h(coop_net_t* n, const coop_state* s) {
    if (!n || !s) return;
    pthread_mutex_lock(&n->mu);
    {   /* a button pressed in a frame that is not sent yet still goes out once */
        uint16_t held = n->dirty ? n->pub.buttons : 0;
        n->pub = *s; n->pub.buttons |= held;
    }
    n->pub_ts = coop_net_now_ms(); n->have_pub = 1; n->dirty = 1;
    pthread_mutex_unlock(&n->mu);
}

static float lerpf(float a, float b, float t) { return a + (b - a) * t; }
static float lerp_angle(float a, float b, float t) {
    float d = b - a;
    while (d > 3.14159265f) d -= 6.28318531f;
    while (d < -3.14159265f) d += 6.28318531f;
    return a + d * t;
}

int coop_net_remote_h(coop_net_t* n, coop_state* out, uint32_t now_ms) {
    int ok = 0;
    if (!n || !out) return 0;
    pthread_mutex_lock(&n->mu);
    if (n->have_rx && n->count > 0) {
        int64_t now64 = n->last_arr64 + (int32_t)(now_ms - (uint32_t)n->last_arr64);
        if (now64 - n->last_arr64 <= (int64_t)COOP_NET_SILENCE_MS) {
            double st = (double)now64 - (double)COOP_NET_INTERP_DELAY_MS - n->offset;
            const snap_t* first = ring_at(n, 0);
            const snap_t* last = ring_at(n, n->count - 1);
            if (st >= (double)last->ts) {
                double e = st - (double)last->ts;
                *out = last->s;
                if (e > (double)COOP_NET_EXTRAP_MAX_MS) {
                    e = (double)COOP_NET_EXTRAP_MAX_MS;
                    out->vx = out->vy = out->vz = 0;      /* frozen */
                }
                out->x += last->s.vx * (float)(e / 1000.0);
                out->y += last->s.vy * (float)(e / 1000.0);
                out->z += last->s.vz * (float)(e / 1000.0);
            } else if (st <= (double)first->ts) {
                *out = first->s;
            } else {
                int i = n->count - 2;
                while (i > 0 && (double)ring_at(n, i)->ts > st) i--;
                {
                    const snap_t* a = ring_at(n, i); const snap_t* b = ring_at(n, i + 1);
                    double span = (double)(b->ts - a->ts);
                    float t = span > 0 ? (float)((st - (double)a->ts) / span) : 1.0f;
                    *out = (t >= 0.5f) ? b->s : a->s;      /* discrete fields: nearest */
                    out->x = lerpf(a->s.x, b->s.x, t); out->y = lerpf(a->s.y, b->s.y, t); out->z = lerpf(a->s.z, b->s.z, t);
                    out->vx = lerpf(a->s.vx, b->s.vx, t); out->vy = lerpf(a->s.vy, b->s.vy, t); out->vz = lerpf(a->s.vz, b->s.vz, t);
                    out->heading = lerp_angle(a->s.heading, b->s.heading, t);
                }
            }
            ok = 1;
        }
    }
    pthread_mutex_unlock(&n->mu);
    return ok;
}

int coop_net_latest_h(coop_net_t* n, coop_state* out, uint32_t now_ms, uint32_t* age_ms, uint64_t* rx_count) {
    int ok = 0;
    if (!n || !out) return 0;
    pthread_mutex_lock(&n->mu);
    if (rx_count) *rx_count = n->st.received;
    if (n->have_rx && n->count > 0) {
        int64_t now64 = n->last_arr64 + (int32_t)(now_ms - (uint32_t)n->last_arr64);
        int64_t age = now64 - n->last_arr64;
        if (age < 0) age = 0;
        if (age <= (int64_t)COOP_NET_SILENCE_MS) {
            *out = ring_at(n, n->count - 1)->s;
            out->buttons |= n->btn_acc;   /* a tap that came and went between two reads */
            n->btn_acc = 0;
            if (age_ms) *age_ms = (uint32_t)age;
            ok = 1;
        }
    }
    pthread_mutex_unlock(&n->mu);
    return ok;
}

void coop_net_stats_h(coop_net_t* n, coop_net_stat_t* out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->rtt_ms = -1; out->last_rx_age_ms = UINT32_MAX;
    if (!n) return;
    pthread_mutex_lock(&n->mu);
    *out = n->st;
    if (n->have_rx) out->last_rx_age_ms = (uint32_t)((int64_t)coop_net_now_ms() - (uint32_t)n->last_arr64);
    pthread_mutex_unlock(&n->mu);
}

#ifdef COOP_NET_TEST
coop_net_t* coop_net_test_open_offline(void) { return open_impl(NULL, 0, 1); }
void coop_net_test_set_drop(coop_net_t* n, coop_net_drop_fn fn, void* user) { n->drop = fn; n->drop_user = user; }
void coop_net_test_inject(coop_net_t* n, const uint8_t* pkt, size_t len, uint32_t arrival_ms) { rx_packet(n, pkt, len, arrival_ms); }
int coop_net_test_pending(coop_net_t* n, coop_state* out) {
    int d;
    pthread_mutex_lock(&n->mu); d = n->dirty; if (d) *out = n->pub; pthread_mutex_unlock(&n->mu);
    return d;
}
#endif

/* ---- singleton ------------------------------------------------------------ */
static coop_net_t* g_net;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

int coop_net_start(const char* send_ip_port, int recv_port) {
    int rc = -1;
    pthread_mutex_lock(&g_mu);
    if (!g_net) { g_net = coop_net_open(send_ip_port, recv_port); rc = g_net ? 0 : -1; }
    pthread_mutex_unlock(&g_mu);
    return rc;
}
void coop_net_stop(void) {
    pthread_mutex_lock(&g_mu);
    coop_net_close(g_net); g_net = NULL;
    pthread_mutex_unlock(&g_mu);
}
void coop_net_publish(const coop_state* s) {
    pthread_mutex_lock(&g_mu); coop_net_publish_h(g_net, s); pthread_mutex_unlock(&g_mu);
}
int coop_net_remote(coop_state* out, uint32_t now_ms) {
    int r;
    pthread_mutex_lock(&g_mu); r = coop_net_remote_h(g_net, out, now_ms); pthread_mutex_unlock(&g_mu);
    return r;
}
int coop_net_latest(coop_state* out, uint32_t now_ms, uint32_t* age_ms, uint64_t* rx_count) {
    int r;
    pthread_mutex_lock(&g_mu); r = coop_net_latest_h(g_net, out, now_ms, age_ms, rx_count); pthread_mutex_unlock(&g_mu);
    return r;
}
void coop_net_stats(coop_net_stat_t* out) {
    pthread_mutex_lock(&g_mu); coop_net_stats_h(g_net, out); pthread_mutex_unlock(&g_mu);
}
