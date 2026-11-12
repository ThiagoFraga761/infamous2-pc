/* coop_session_test.c - the remote session on localhost: address parsing, handshake (IPv4 and
 * IPv6), refused builds, ping, disconnect both ways, a lost link and the reconnect, the input
 * uplink's ordering under loss, taps, and the 120 Hz sender. No game, no video.
 * Build: see run_coop_net_test.sh (or the liftless CMake, ctest -R coop_session). */
#include "../coop_session.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#  include <windows.h>
static void msleep(unsigned ms) { Sleep(ms); }
#else
static void msleep(unsigned ms) { struct timespec t = { (time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L }; nanosleep(&t, NULL); }
#endif

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("  FAIL %s:%d: %s -- ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint16_t g_port = 47900;

static cs_t* host_up(const cs_opts* o)
{
    char err[200];
    for (int i = 0; i < 50; i++) {
        cs_t* h = cs_open_host(g_port, o, err, sizeof err);
        if (h) return h;
        g_port++;
    }
    printf("  no free port: %s\n", err);
    return NULL;
}

static cr_state state_of(cs_t* s) { cr_status st; cs_status(s, &st); return st.state; }

static int wait_state(cs_t* s, cr_state want, unsigned ms)
{
    for (unsigned t = 0; t < ms; t += 5) { if (state_of(s) == want) return 1; msleep(5); }
    return state_of(s) == want;
}

static cs_opts opts(void) { cs_opts o; memset(&o, 0, sizeof o); o.no_video = 1; o.quality = 1; return o; }

static void join_addr(char* b, size_t n, const char* ip) { snprintf(b, n, strchr(ip, ':') ? "[%s]:%u" : "%s:%u", ip, g_port); }

/* ---- pure pieces --------------------------------------------------------------------- */
static void test_parse(void)
{
    char h[128]; uint16_t p;
    printf("address parsing\n");
    CHECK(cs_parse_addr("100.87.111.54", h, sizeof h, &p, 47100) == 0 && !strcmp(h, "100.87.111.54") && p == 47100, "v4 bare");
    CHECK(cs_parse_addr(" 10.0.0.2:5000 ", h, sizeof h, &p, 47100) == 0 && !strcmp(h, "10.0.0.2") && p == 5000, "v4 port, spaces");
    CHECK(cs_parse_addr("[fd7a:115c:a1e0::1]:47123", h, sizeof h, &p, 47100) == 0 && !strcmp(h, "fd7a:115c:a1e0::1") && p == 47123, "v6 port");
    CHECK(cs_parse_addr("fd7a:115c:a1e0::1", h, sizeof h, &p, 47100) == 0 && !strcmp(h, "fd7a:115c:a1e0::1") && p == 47100, "v6 bare");
    CHECK(cs_parse_addr("[::1]", h, sizeof h, &p, 47100) == 0 && !strcmp(h, "::1") && p == 47100, "v6 brackets, no port");
    CHECK(cs_parse_addr("pc.tail1234.ts.net:47100", h, sizeof h, &p, 1) == 0 && !strcmp(h, "pc.tail1234.ts.net"), "name");
    CHECK(cs_parse_addr("1.2.3.4:0", h, sizeof h, &p, 47100) != 0, "port 0");
    CHECK(cs_parse_addr("1.2.3.4:70000", h, sizeof h, &p, 47100) != 0, "port too big");
    CHECK(cs_parse_addr("1.2.3.4:", h, sizeof h, &p, 47100) != 0, "empty port");
    CHECK(cs_parse_addr("", h, sizeof h, &p, 47100) != 0, "empty");
    CHECK(cs_parse_addr("[::1", h, sizeof h, &p, 47100) != 0, "open bracket");
    CHECK(cs_parse_addr("[::1]x", h, sizeof h, &p, 47100) != 0, "junk after bracket");
    CHECK(cs_parse_addr("a b:1", h, sizeof h, &p, 47100) != 0, "space inside");
    CHECK(strstr(cs_build_id(), "-p1") != NULL, "build id carries the protocol: %s", cs_build_id());
    CHECK(cs_quality_preset(-3) == cs_quality_preset(0) && cs_quality_preset(99) == cs_quality_preset(CS_QUALITY_N - 1), "preset clamp");
}

/* ---- handshake ----------------------------------------------------------------------- */
static void test_handshake(const char* ip)
{
    printf("handshake over %s\n", ip);
    cs_opts o = opts();
    cs_t* h = host_up(&o);
    if (!h) { CHECK(0, "host"); return; }
    CHECK(state_of(h) == CR_HOSTING, "host state %d", state_of(h));
    char a[96]; join_addr(a, sizeof a, ip);
    cs_t* c = cs_open_join(a, CR_DEFAULT_PORT, &o);
    CHECK(c != NULL, "join");
    if (!c) { cs_close(h); return; }
    if (!strcmp(ip, "::1") && !wait_state(c, CR_CONNECTED, 1500) && state_of(c) == CR_OFF) {
        char e[200]; cs_error(c, e, sizeof e);
        printf("  (no IPv6 loopback here: %s) skipped\n", e);
        cs_close(c); cs_close(h); return;
    }
    CHECK(wait_state(c, CR_CONNECTED, 2000), "client connected (state %d)", state_of(c));
    CHECK(wait_state(h, CR_CONNECTED, 2000), "host connected (state %d)", state_of(h));
    cr_status hs, chs; cs_status(h, &hs); cs_status(c, &chs);
    CHECK(hs.is_host == 1 && chs.is_host == 0, "roles");
    CHECK(hs.peer[0] && strstr(chs.peer, ip), "peers: host sees %s, client sees %s", hs.peer, chs.peer);
    msleep(600);   /* ping: echoes both ways */
    cs_status(h, &hs); cs_status(c, &chs);
    CHECK(hs.rtt_ms >= 0 && hs.rtt_ms < 50, "host rtt %d", hs.rtt_ms);
    CHECK(chs.rtt_ms >= 0 && chs.rtt_ms < 50, "client rtt %d", chs.rtt_ms);
    CHECK(hs.loss_pct < 1.0f && chs.loss_pct < 1.0f, "loss %.1f / %.1f", (double)hs.loss_pct, (double)chs.loss_pct);
    /* the friend leaves: the host is waiting again at once, not after the lost timeout */
    cs_close(c);
    CHECK(wait_state(h, CR_HOSTING, 500), "host back to hosting after DISCONNECT (state %d)", state_of(h));
    cs_close(h);
}

/* ---- refused build, busy --------------------------------------------------------------- */
static void test_refused(void)
{
    printf("refused build, busy host\n");
    cs_opts o = opts();
    cs_t* h = host_up(&o);
    if (!h) { CHECK(0, "host"); return; }
    char a[96]; join_addr(a, sizeof a, "127.0.0.1");
    cs_opts bad = opts(); bad.build = "if2-other-p1";
    cs_t* c = cs_open_join(a, CR_DEFAULT_PORT, &bad);
    CHECK(wait_state(c, CR_OFF, 2000), "mismatched client ends (state %d)", state_of(c));
    char e[200]; cs_error(c, e, sizeof e);
    CHECK(strstr(e, "Versão diferente") && strstr(e, cs_build_id()) && strstr(e, "if2-other-p1"), "reason names both builds: \"%s\"", e);
    CHECK(state_of(h) == CR_HOSTING, "host still hosting (state %d)", state_of(h));
    cs_counters ct; cs_get_counters(h, &ct);
    CHECK(ct.refused_peers >= 1, "host counted the refusal (%u)", ct.refused_peers);
    cs_close(c);

    /* the same build is taken; a second friend is told the host is busy */
    cs_t* c1 = cs_open_join(a, CR_DEFAULT_PORT, &o);
    CHECK(wait_state(c1, CR_CONNECTED, 2000), "first friend in");
    cs_t* c2 = cs_open_join(a, CR_DEFAULT_PORT, &o);
    CHECK(wait_state(c2, CR_OFF, 2000), "second friend refused (state %d)", state_of(c2));
    cs_error(c2, e, sizeof e);
    CHECK(strstr(e, "outra pessoa") != NULL, "busy reason: \"%s\"", e);
    CHECK(state_of(c1) == CR_CONNECTED, "first friend untouched");
    cs_close(c2);

    /* the host ends it: the friend is told why */
    cs_close(h);
    CHECK(wait_state(c1, CR_OFF, 1000), "friend sees the host leave (state %d)", state_of(c1));
    cs_error(c1, e, sizeof e);
    CHECK(strstr(e, "encerrou") != NULL, "reason: \"%s\"", e);
    cs_close(c1);

    /* any_build: the host takes another build */
    cs_opts any = opts(); any.any_build = 1;
    h = host_up(&any);
    join_addr(a, sizeof a, "127.0.0.1");
    c = cs_open_join(a, CR_DEFAULT_PORT, &bad);
    CHECK(wait_state(c, CR_CONNECTED, 2000), "any_build host accepts another build");
    cs_close(c); cs_close(h);

    /* nobody there: the join gives up only after CS_JOIN_GIVEUP_MS, so just see it keep trying */
    c = cs_open_join("127.0.0.1:9", CR_DEFAULT_PORT, &o);
    msleep(300);
    CHECK(state_of(c) == CR_JOINING, "still joining a silent address");
    cs_close(c);
    c = cs_open_join("not an address", CR_DEFAULT_PORT, &o);
    CHECK(wait_state(c, CR_OFF, 1000), "malformed address ends the join");
    cs_error(c, e, sizeof e);
    CHECK(strstr(e, "inválido") != NULL, "reason: \"%s\"", e);
    cs_close(c);
}

/* ---- lost link, reconnect -------------------------------------------------------------- */
static volatile int g_drop_all;
static int drop_all(void* u, int type, uint32_t seq) { (void)u; (void)type; (void)seq; return g_drop_all; }

static void test_lost(void)
{
    printf("lost link and reconnect\n");
    cs_opts o = opts(); o.lost_ms = 400;
    cs_t* h = host_up(&o);
    char a[96]; join_addr(a, sizeof a, "127.0.0.1");
    cs_t* c = cs_open_join(a, CR_DEFAULT_PORT, &o);
    CHECK(wait_state(c, CR_CONNECTED, 2000) && wait_state(h, CR_CONNECTED, 2000), "connected");
    cr_status st; cs_status(h, &st);
    char peer_before[64]; snprintf(peer_before, sizeof peer_before, "%s", st.peer);

    /* the friend's packets stop: the host loses them, then takes them back */
    cs_set_drop(c, drop_all, NULL); g_drop_all = 1;
    CHECK(wait_state(h, CR_LOST, 1500), "host sees the friend lost (state %d)", state_of(h));
    CHECK(state_of(c) == CR_CONNECTED, "the friend still hears the host");
    g_drop_all = 0;
    CHECK(wait_state(h, CR_CONNECTED, 1000), "host takes the friend back (state %d)", state_of(h));
    cs_status(h, &st);
    CHECK(!strcmp(st.peer, peer_before), "same friend: %s / %s", st.peer, peer_before);

    /* the host's packets stop: the friend loses it, sends HELLO again, and is welcomed back */
    cs_set_drop(c, NULL, NULL);
    cs_set_drop(h, drop_all, NULL); g_drop_all = 1;
    CHECK(wait_state(c, CR_LOST, 1500), "friend sees the host lost (state %d)", state_of(c));
    g_drop_all = 0;
    CHECK(wait_state(c, CR_CONNECTED, 2500), "friend reconnected (state %d)", state_of(c));
    CHECK(state_of(h) == CR_CONNECTED, "host connected");
    cs_close(c); cs_close(h);
}

/* ---- input uplink ------------------------------------------------------------------------ */
#define NS 300
static struct { pthread_mutex_t mu; uint32_t seq[4 * NS]; cs_sample smp[4 * NS]; int n; } g_rx = { PTHREAD_MUTEX_INITIALIZER, {0}, {{0}}, 0 };
static void on_sample(void* u, uint32_t seq, const cs_sample* p)
{
    (void)u;
    pthread_mutex_lock(&g_rx.mu);
    if (g_rx.n < 4 * NS) { g_rx.seq[g_rx.n] = seq; g_rx.smp[g_rx.n] = *p; g_rx.n++; }
    pthread_mutex_unlock(&g_rx.mu);
}
static int rx_count(void) { pthread_mutex_lock(&g_rx.mu); int n = g_rx.n; pthread_mutex_unlock(&g_rx.mu); return n; }

static volatile int g_drop_mode;   /* 1: every third INPUT; 2: a run of 4 INPUTs from seq 40 */
static int drop_input(void* u, int type, uint32_t seq)
{
    (void)u;
    if (type != CS_T_INPUT) return 0;
    if (g_drop_mode == 1) return seq % 3u == 1u;
    if (g_drop_mode == 2) return seq >= 40u && seq < 44u;
    return 0;
}

static struct { pthread_mutex_t mu; int fed, cleared; uint16_t seen; } g_sink = { PTHREAD_MUTEX_INITIALIZER, 0, 0, 0 };
static void sink(void* u, int active, const cs_sample* p)
{
    (void)u;
    pthread_mutex_lock(&g_sink.mu);
    if (active) { g_sink.fed++; g_sink.seen |= p->buttons; } else g_sink.cleared++;
    pthread_mutex_unlock(&g_sink.mu);
}

static void test_input(void)
{
    printf("input uplink: order, loss, taps, 120 Hz\n");
    cs_opts o = opts(); o.lost_ms = 2000;
    cs_t* h = host_up(&o);
    cs_set_sample_cb(h, on_sample, NULL);
    cs_set_pad_sink(h, sink, NULL);
    cs_opts m = o; m.manual_input = 1;
    char a[96]; join_addr(a, sizeof a, "127.0.0.1");
    cs_t* c = cs_open_join(a, CR_DEFAULT_PORT, &m);
    CHECK(wait_state(c, CR_CONNECTED, 2000) && wait_state(h, CR_CONNECTED, 2000), "connected");

    /* every third datagram lost: the history in the next one covers it, nothing goes missing */
    cs_set_drop(c, drop_input, NULL); g_drop_mode = 1;
    int taps = 0;
    for (int i = 0; i < NS; i++) {
        cs_sample p; memset(&p, 0, sizeof p);
        p.lx = (uint8_t)i; p.ly = 128; p.rx = 128; p.ry = 128;
        if (i % 10 == 3) { p.buttons = 0x4000; taps++; }   /* CROSS for one sample only */
        CHECK(cs_send_sample(c, &p) == 0, "send %d", i);
        msleep(1);
    }
    for (int t = 0; t < 200 && rx_count() < NS - 1; t++) msleep(5);
    msleep(30);
    pthread_mutex_lock(&g_rx.mu);
    const int n = g_rx.n;
    int ordered = 1, taps_seen = 0, sticks_ok = 1;
    for (int i = 0; i < n; i++) {
        if (i && g_rx.seq[i] != g_rx.seq[i - 1] + 1u) ordered = 0;
        if (g_rx.smp[i].buttons & 0x4000) taps_seen++;
        if (g_rx.smp[i].lx != (uint8_t)(g_rx.seq[i] - 1u)) sticks_ok = 0;
    }
    pthread_mutex_unlock(&g_rx.mu);
    /* the last sample may sit in a dropped datagram with no later one to carry it */
    CHECK(n >= NS - 1 && n <= NS, "samples applied %d of %d", n, NS);
    CHECK(ordered, "in order, no gaps, each once");
    CHECK(sticks_ok, "each sample is the one sent with that number");
    CHECK(taps_seen >= taps - 1, "one-sample taps seen %d of %d", taps_seen, taps);
    cs_counters ct; cs_get_counters(h, &ct);
    CHECK(ct.samples_lost == 0, "no sample lost (%llu)", (unsigned long long)ct.samples_lost);
    msleep(20);
    pthread_mutex_lock(&g_sink.mu);
    CHECK(g_sink.fed > 0 && (g_sink.seen & 0x4000), "the pad sink got the taps (fed %d, buttons 0x%04X)", g_sink.fed, g_sink.seen);
    pthread_mutex_unlock(&g_sink.mu);

    /* four datagrams in a row lost: the next one's history covers three of them -- one lost, counted */
    cs_close(c);
    CHECK(wait_state(h, CR_HOSTING, 500), "host hosting again");
    pthread_mutex_lock(&g_sink.mu); CHECK(g_sink.cleared >= 1, "pad given back when the friend left"); pthread_mutex_unlock(&g_sink.mu);
    pthread_mutex_lock(&g_rx.mu); g_rx.n = 0; pthread_mutex_unlock(&g_rx.mu);
    c = cs_open_join(a, CR_DEFAULT_PORT, &m);
    CHECK(wait_state(c, CR_CONNECTED, 2000), "reconnected");
    cs_set_drop(c, drop_input, NULL); g_drop_mode = 2;
    for (int i = 0; i < 80; i++) {
        cs_sample p; memset(&p, 0, sizeof p); p.lx = p.ly = p.rx = p.ry = 128;
        cs_send_sample(c, &p);
        msleep(1);
    }
    msleep(50);
    cs_get_counters(h, &ct);
    CHECK(ct.samples_lost == 1, "a 4-datagram hole loses exactly 1 sample (%llu)", (unsigned long long)ct.samples_lost);
    CHECK(rx_count() == 79, "the rest applied (%d)", rx_count());
    cs_close(c);

    /* the automatic sender: 120 samples a second, whatever the pad is pushed at */
    pthread_mutex_lock(&g_rx.mu); g_rx.n = 0; pthread_mutex_unlock(&g_rx.mu);
    c = cs_open_join(a, CR_DEFAULT_PORT, &o);
    CHECK(wait_state(c, CR_CONNECTED, 2000), "auto client connected");
    msleep(100);
    const int n0 = rx_count();
    for (int i = 0; i < 100; i++) {   /* pushes at ~100 Hz; one tap shorter than a sample */
        cs_sample p; memset(&p, 0, sizeof p); p.lx = p.ly = p.rx = p.ry = 128;
        if (i == 50) { p.buttons = 0x0010; cs_pad(c, &p); p.buttons = 0; }
        cs_pad(c, &p);
        msleep(10);
    }
    const int got = rx_count() - n0;
    int up = 0;
    pthread_mutex_lock(&g_rx.mu);
    for (int i = 0; i < g_rx.n; i++) if (g_rx.smp[i].buttons & 0x0010) up++;
    pthread_mutex_unlock(&g_rx.mu);
    /* ~1.0-1.2 s of pushing; the sleeps run long on a busy machine */
    CHECK(got >= 100 && got <= 175, "samples in the pushing window: %d (120/s expected)", got);
    CHECK(up >= 1, "a tap between two samples still arrives (%d)", up);
    cs_close(c); cs_close(h);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    test_parse();
    test_handshake("127.0.0.1");
    test_handshake("::1");
    test_refused();
    test_lost();
    test_input();
    if (g_fail) { printf("coop_session_test: %d FAILED\n", g_fail); return 1; }
    printf("coop_session_test: all passed\n");
    return 0;
}
