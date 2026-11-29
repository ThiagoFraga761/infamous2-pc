/* coop_session_test.c - the remote session on localhost: address parsing, handshake (IPv4 and
 * IPv6), refused builds, ping, disconnect both ways, a lost link and the reconnect, the input
 * uplink's ordering under loss, taps, and the 120 Hz sender. No game, no video.
 * Build: see run_coop_net_test.sh (or the liftless CMake, ctest -R coop_session). */
#include "../coop_session.h"
#include "../coop_auth.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
static void msleep(unsigned ms) { Sleep(ms); }
static double now_s(void) { return (double)GetTickCount64() / 1000.0; }
typedef SOCKET raw_sock;
static void raw_close(raw_sock s) { closesocket(s); }
#else
#  include <arpa/inet.h>
#  include <netinet/in.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <unistd.h>
static void msleep(unsigned ms) { struct timespec t = { (time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L }; nanosleep(&t, NULL); }
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
typedef int raw_sock;
static void raw_close(raw_sock s) { close(s); }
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
    CHECK(strstr(cs_build_id(), "-p2.") != NULL, "build id carries the protocol and wire revision: %s", cs_build_id());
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

    /* another commit with the same wire (a released infamous_join against a newer game): in */
    { char ob[64]; snprintf(ob, sizeof ob, "if2-0123456789%s", strrchr(cs_build_id(), '-'));
      cs_opts same = opts(); same.build = ob;
      cs_t* h2 = host_up(&o);
      join_addr(a, sizeof a, "127.0.0.1");
      cs_t* c3 = cs_open_join(a, CR_DEFAULT_PORT, &same);
      CHECK(wait_state(c3, CR_CONNECTED, 2000), "another commit, same wire (%s): connected", ob);
      cs_close(c3); cs_close(h2); }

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
    const double w0 = now_s();
    for (int i = 0; i < 100; i++) {   /* pushes at ~100 Hz; one tap shorter than a sample */
        cs_sample p; memset(&p, 0, sizeof p); p.lx = p.ly = p.rx = p.ry = 128;
        if (i == 50) { p.buttons = 0x0010; cs_pad(c, &p); p.buttons = 0; }
        cs_pad(c, &p);
        msleep(10);
    }
    const int got = rx_count() - n0;
    const double win = now_s() - w0;   /* >= 1.0 s; a busy runner oversleeps it (3 s seen on macOS) */
    int up = 0;
    pthread_mutex_lock(&g_rx.mu);
    for (int i = 0; i < g_rx.n; i++) if (g_rx.smp[i].buttons & 0x0010) up++;
    pthread_mutex_unlock(&g_rx.mu);
    /* 120 a second over the window actually measured, not the one the sleeps asked for */
    CHECK(got >= (int)(120.0 * win * 0.8) && got <= (int)(120.0 * win * 1.25) + 6,
          "samples in the pushing window: %d in %.2f s (120/s expected)", got, win);
    CHECK(up >= 1, "a tap between two samples still arrives (%d)", up);
    cs_close(c); cs_close(h);
}


/* ---- pairing code: the primitives against published vectors ------------------------------ */
static int hex_is(const uint8_t* b, size_t n, const char* hex)
{
    char t[3];
    for (size_t i = 0; i < n; i++) { snprintf(t, sizeof t, "%02x", b[i]); if (strncmp(t, hex + 2 * i, 2)) return 0; }
    return 1;
}

static void test_auth_primitives(void)
{
    printf("SHA-256, HMAC, PBKDF2 (FIPS 180-4, RFC 4231, RFC 7914 vectors); codes\n");
    uint8_t d[32];
    cauth_sha256("abc", 3, d);
    CHECK(hex_is(d, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "sha256(abc)");
    cauth_sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, d);
    CHECK(hex_is(d, 32, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), "sha256(2 blocks)");
    cauth_hmac((const uint8_t*)"Jefe", 4, "what do ya want for nothing?", 28, d);
    CHECK(hex_is(d, 32, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"), "hmac rfc4231 #2");
    cauth_pbkdf2("passwd", 6, "salt", 4, 1, d, 32);
    CHECK(hex_is(d, 32, "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"), "pbkdf2 c=1");
    cauth_pbkdf2("Password", 8, "NaCl", 4, 80000, d, 32);
    CHECK(hex_is(d, 32, "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"), "pbkdf2 c=80000");
    char code[16], n1[16], n2[16];
    CHECK(cauth_new_code(code) == 0 && strlen(code) == 9 && code[4] == '-', "new code %s", code);
    CHECK(cauth_norm_code(code, n1) == 0 && strlen(n1) == 8, "normalised %s", n1);
    char low[16]; snprintf(low, sizeof low, "%s", code);
    for (char* q = low; *q; q++) if (*q >= 'A' && *q <= 'Z') *q = (char)(*q - 'A' + 'a');
    CHECK(cauth_norm_code(low, n2) == 0 && !strcmp(n1, n2), "lower case and dash: %s", n2);
    CHECK(cauth_norm_code("K7QX M2PD", n2) == 0 && !strcmp(n2, "K7QXM2PD"), "space");
    CHECK(cauth_norm_code("K7QX-M2P0", n2) != 0 && cauth_norm_code("K7QX-M2P", n2) != 0 && cauth_norm_code("K7QX-M2PDA", n2) != 0, "bad codes");
    uint8_t k1[32], k2[32];
    cauth_key_from_code("k7qx-m2pd", k1); cauth_key_from_code("K7QXM2PD", k2);
    CHECK(!memcmp(k1, k2, 32), "same key however it is typed");
    cauth_key_from_code("K7QX-M2PE", k2);
    CHECK(memcmp(k1, k2, 32) != 0, "another code, another key");
}

/* ---- a stranger on the network: raw datagrams to the host -------------------------------- */
static raw_sock raw_open(void)
{
    raw_sock r = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = 0;
    bind(r, (struct sockaddr*)&a, sizeof a);
    return r;
}
static void raw_send(raw_sock r, const uint8_t* p, size_t n)
{
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons(g_port);
    sendto(r, (const char*)p, (int)n, 0, (struct sockaddr*)&a, sizeof a);
}
/* datagrams that come back within ms; the type of the last one in *type */
static int raw_drain(raw_sock r, unsigned ms, int* type)
{
    int n = 0;
    for (unsigned t = 0; t < ms; t += 10) {
        fd_set fs; FD_ZERO(&fs); FD_SET(r, &fs);
        struct timeval tv = { 0, 10000 };
        if (select((int)r + 1, &fs, NULL, NULL, &tv) <= 0) continue;
        uint8_t b[512];
        const int k = (int)recv(r, (char*)b, sizeof b, 0);
        if (k >= 6) { n++; if (type) *type = b[5]; }
    }
    return n;
}

static void test_pairing(void)
{
    printf("pairing code: wrong code refused, a copied HELLO cannot move the video, strangers rate-limited\n");
    cs_opts ho = opts(); ho.code = "K7QX-M2PD";
    cs_t* h = host_up(&ho);
    if (!h) { CHECK(0, "host"); return; }
    char a[96]; join_addr(a, sizeof a, "127.0.0.1");

    cs_opts bad = opts(); bad.code = "K7QX-M2PE";
    cs_t* c = cs_open_join(a, CR_DEFAULT_PORT, &bad);
    CHECK(wait_state(c, CR_OFF, 2000), "wrong code ends the join (state %d)", state_of(c));
    char e[200]; cs_error(c, e, sizeof e);
    CHECK(strstr(e, "Código errado") != NULL, "reason: \"%s\"", e);
    CHECK(state_of(h) == CR_HOSTING, "host still waiting");
    cs_close(c);

    cs_opts good = opts(); good.code = "k7qx m2pd";   /* typed loosely */
    c = cs_open_join(a, CR_DEFAULT_PORT, &good);
    CHECK(wait_state(c, CR_CONNECTED, 2000) && wait_state(h, CR_CONNECTED, 2000), "right code connects");
    cs_counters ct; cs_get_counters(h, &ct);
    CHECK(ct.challenges >= 1, "the new address had to answer a challenge (%u)", ct.challenges);
    cr_status hs; cs_status(h, &hs);
    char peer[64]; snprintf(peer, sizeof peer, "%s", hs.peer);

    /* the friend's own HELLO, copied and sent from another address (what a forged source does):
     * the host answers with a challenge to that address and keeps the friend */
    uint8_t cap[256]; size_t capn = 0;
    cs_close(c);
    CHECK(wait_state(h, CR_HOSTING, 1000), "friend left");
    c = cs_open_join(a, CR_DEFAULT_PORT, &good);
    CHECK(wait_state(c, CR_CONNECTED, 2000), "friend back");
    capn = cs_test_last_hello(c, cap, sizeof cap);   /* the one that carried the cookie */
    cs_status(h, &hs); snprintf(peer, sizeof peer, "%s", hs.peer);
    raw_sock r = raw_open();
    int type = 0;
    if (capn) {
        /* while the friend plays: busy */
        raw_send(r, cap, capn);
        CHECK(raw_drain(r, 200, &type) == 1 && type == CS_T_REJECT, "while connected the copy is told busy (type %d)", type);
        /* the friend's Wi-Fi drops (the window C1 is about): the copy gets a challenge it cannot
         * answer from there, and the slot stays the friend's */
        cs_set_drop(c, drop_all, NULL); g_drop_all = 1;
        CHECK(wait_state(h, CR_LOST, 4000), "host sees the friend lost");
        cs_get_counters(h, &ct);
        const uint32_t ch0 = ct.challenges;
        raw_send(r, cap, capn);
        CHECK(raw_drain(r, 200, &type) == 1 && type == CS_T_CHALLENGE, "the copy gets a challenge, nothing else (type %d)", type);
        cs_status(h, &hs);
        CHECK(!strcmp(hs.peer, peer) && hs.state == CR_LOST, "the friend keeps the slot: %s / %s (state %d)", hs.peer, peer, hs.state);
        cs_get_counters(h, &ct);
        CHECK(ct.challenges == ch0 + 1, "one challenge (%u)", ct.challenges - ch0);
        g_drop_all = 0; cs_set_drop(c, NULL, NULL);
        CHECK(wait_state(h, CR_CONNECTED, 3000), "the real friend comes back");
    } else CHECK(0, "no HELLO captured");

    /* garbage sealed with another key, and a flood: few replies, the session untouched */
    cs_close(c);
    CHECK(wait_state(h, CR_HOSTING, 1000), "friend left again");
    if (capn) {
        cs_get_counters(h, &ct);
        const uint64_t bad0 = ct.bad_mac;
        cap[CS_HDR + 60] ^= 0x5A;   /* inside the player's name: only the MAC no longer matches */
        raw_send(r, cap, capn);
        CHECK(raw_drain(r, 200, &type) == 1 && type == CS_T_REJECT, "tampered HELLO: refused as a wrong code (type %d)", type);
        cs_get_counters(h, &ct);
        CHECK(ct.bad_mac == bad0 + 1, "counted (%llu)", (unsigned long long)(ct.bad_mac - bad0));
        for (int i = 0; i < 200; i++) raw_send(r, cap, capn);
        const int replies = raw_drain(r, 300, NULL);
        CHECK(replies <= 6, "200 forged HELLOs, %d replies", replies);
        cs_get_counters(h, &ct);
        CHECK(ct.rate_limited >= 150, "held back %u", ct.rate_limited);
        CHECK(state_of(h) == CR_HOSTING, "host still waiting for its friend");
    }
    raw_close(r);
    cs_close(h);
}

/* ---- the clock past 2^31 ms, analog triggers, P2 at rest ---------------------------------- */
static struct { pthread_mutex_t mu; cs_sample last; int active; int n; } g_feed = { PTHREAD_MUTEX_INITIALIZER, {0}, 0, 0 };
static void feed_sink(void* u, int active, const cs_sample* p)
{
    (void)u;
    pthread_mutex_lock(&g_feed.mu); g_feed.last = *p; g_feed.active = active; g_feed.n++; pthread_mutex_unlock(&g_feed.mu);
}
static cs_sample fed(void) { pthread_mutex_lock(&g_feed.mu); cs_sample p = g_feed.last; pthread_mutex_unlock(&g_feed.mu); return p; }

static void test_clock_and_pad(uint32_t offset)
{
    printf("pad on port 1 with the clock at 0x%08X: no stuck buttons, analog L2/R2, rest when quiet\n", offset);
    cs_test_clock_offset_ms(offset);
    cs_opts o = opts(); o.lost_ms = 600;
    cs_t* h = host_up(&o);
    if (!h) { CHECK(0, "host"); cs_test_clock_offset_ms(0); return; }
    cs_set_pad_sink(h, feed_sink, NULL);
    cs_opts m = o; m.manual_input = 1;
    char a[96]; join_addr(a, sizeof a, "127.0.0.1");
    cs_t* c = cs_open_join(a, CR_DEFAULT_PORT, &m);
    CHECK(wait_state(c, CR_CONNECTED, 2000) && wait_state(h, CR_CONNECTED, 2000), "connected");
    cs_sample p = cs_neutral();
    for (int i = 0; i < 10; i++) { cs_send_sample(c, &p); msleep(5); }
    msleep(30);
    CHECK(fed().buttons == 0, "nothing pressed reads as nothing (0x%04X)", fed().buttons);
    p.buttons = 0x0008; p.l2 = 77; p.r2 = 201; p.rx = 30;
    cs_send_sample(c, &p);
    msleep(20);
    cs_sample f = fed();
    CHECK(f.buttons == 0x0008 && f.l2 == 77 && f.r2 == 201 && f.rx == 30, "press with triggers: 0x%04X l2 %u r2 %u rx %u", f.buttons, f.l2, f.r2, f.rx);
    p = cs_neutral();
    cs_send_sample(c, &p);
    msleep(120);
    cs_send_sample(c, &p);
    msleep(20);
    f = fed();
    CHECK(f.buttons == 0 && f.l2 == 0 && f.r2 == 0, "released after the hold (0x%04X)", f.buttons);

    /* the friend keeps a stick pushed, then goes quiet: P2 stops within CS_INPUT_STALE_MS */
    p.lx = 255; p.r2 = 150;
    for (int i = 0; i < 5; i++) { cs_send_sample(c, &p); msleep(5); }
    msleep(20);
    CHECK(fed().lx == 255, "stick pushed (%u)", fed().lx);
    msleep(CS_INPUT_STALE_MS + 150);
    f = fed();
    CHECK(f.lx == 128 && f.ly == 128 && f.r2 == 0 && !f.buttons, "at rest after the input stopped (lx %u r2 %u)", f.lx, f.r2);
    cs_counters ct; cs_get_counters(h, &ct);
    CHECK(ct.neutral_feeds >= 1, "counted (%u)", ct.neutral_feeds);
    /* input again, then the link drops: rest at once, the port stays plugged in */
    for (int i = 0; i < 5; i++) { cs_send_sample(c, &p); msleep(5); }
    msleep(20);
    CHECK(fed().lx == 255, "pushed again");
    cs_set_drop(c, drop_all, NULL); g_drop_all = 1;
    CHECK(wait_state(h, CR_LOST, 2000), "host sees the friend lost");
    msleep(30);
    pthread_mutex_lock(&g_feed.mu); const int act = g_feed.active; pthread_mutex_unlock(&g_feed.mu);
    f = fed();
    CHECK(act == 1 && f.lx == 128 && !f.buttons, "lost: plugged in and at rest (active %d lx %u)", act, f.lx);
    g_drop_all = 0; cs_set_drop(c, NULL, NULL);
    CHECK(wait_state(h, CR_CONNECTED, 2000), "back");
    cs_close(c); cs_close(h);
    cs_test_clock_offset_ms(0);
}

/* ---- the friend's network changes while lost: a new socket, the cookie again -------------- */
static void test_rebind(void)
{
    printf("rebind while lost: new socket, challenge, back\n");
    cs_opts o = opts(); o.lost_ms = 400; o.rebind_ms = 600;
    cs_t* h = host_up(&o);
    if (!h) { CHECK(0, "host"); return; }
    char a[96]; join_addr(a, sizeof a, "127.0.0.1");
    cs_t* c = cs_open_join(a, CR_DEFAULT_PORT, &o);
    CHECK(wait_state(c, CR_CONNECTED, 2000), "connected");
    cs_counters h0; cs_get_counters(h, &h0);
    cs_set_drop(h, drop_all, NULL); g_drop_all = 1;
    CHECK(wait_state(c, CR_LOST, 1500), "friend lost the host");
    msleep(900);   /* past rebind_ms: the friend now talks from another port */
    g_drop_all = 0; cs_set_drop(h, NULL, NULL);
    CHECK(wait_state(c, CR_CONNECTED, 3000), "friend back (state %d)", state_of(c));
    cs_counters cc, hc; cs_get_counters(c, &cc); cs_get_counters(h, &hc);
    CHECK(cc.rebinds >= 1, "rebinds %u", cc.rebinds);
    CHECK(hc.challenges > h0.challenges, "the new port proved itself (%u)", hc.challenges - h0.challenges);
    cs_close(c); cs_close(h);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
#ifdef _WIN32
    timeBeginPeriod(1);   /* as main.cpp does: else Sleep(n) runs to 15.6 ms and the rate checks miss */
#endif
    test_parse();
    test_auth_primitives();
    test_handshake("127.0.0.1");
    test_handshake("::1");
    test_refused();
    test_lost();
    test_input();
    test_pairing();
    test_clock_and_pad(0);
    test_clock_and_pad(0x80000000u - 1500u);   /* crosses 2^31 ms during the test (24.9 days) */
    test_clock_and_pad(0xFFFFFFFFu - 1500u);   /* crosses the 32-bit wrap (49.7 days) */
    test_rebind();
    if (g_fail) { printf("coop_session_test: %d FAILED\n", g_fail); return 1; }
    printf("coop_session_test: all passed\n");
    return 0;
}
