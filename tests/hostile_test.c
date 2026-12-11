/* What the real code does when a server sends something no honest server would (run under the address
 * sanitizer by "make test", with tests/plat_fake.c playing the servers). Every mode must end with "survived".
 *   hostile_test chunk        picture server: a negative chunk size
 *   hostile_test biglen       picture server: a Content-Length far beyond any picture
 *   hostile_test multi N      Steam server: a Multi message nested N deep
 *   hostile_test bomb FILE    Steam server: FILE (gzip) in a Multi, unpacking to far more than we accept
 *   hostile_test bigframe     Steam server: a WebSocket frame that claims to be almost 4 GB
 *   hostile_test hugeframe    Steam server: a WebSocket frame length with the high 32 bits set
 *   hostile_test badaccept    Steam server: the wrong answer to the WebSocket handshake
 *   hostile_test library      Steam server: a games list with odd entries, then one far too long
 *   hostile_test profile      Steam server: a profile for someone else, then the right one
 *   hostile_test store        store replies: odd and hostile front page, search and game page; picture URLs
 */
#include "../src/avatar.h"
#include "../src/pb.h"
#include "../src/steam.h"
#include "../src/store.h"
#include "../src/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern buf_t fake_api, fake_cm, fake_avatar;

static void puts_buf(buf_t *b, const char *s) { buf_put(b, s, strlen(s)); }

/* A frame header that claims len_hi:len_lo bytes, followed by what is really sent. */
static void ws_frame(buf_t *out, uint32_t len_hi, uint32_t len_lo, const void *p, size_t n)
{
    uint8_t h[10] = {0x82, 127};
    h[2] = (uint8_t)(len_hi >> 24); h[3] = (uint8_t)(len_hi >> 16); h[4] = (uint8_t)(len_hi >> 8); h[5] = (uint8_t)len_hi;
    h[6] = (uint8_t)(len_lo >> 24); h[7] = (uint8_t)(len_lo >> 16); h[8] = (uint8_t)(len_lo >> 8); h[9] = (uint8_t)len_lo;
    buf_put(out, h, 10);
    buf_put(out, p, n);
}

/* The handshake reply for the key plat_fake's "random" bytes (all 7) give. */
static void handshake(int good)
{
    uint8_t keyraw[16], digest[20];
    char key[32], both[80], accept[32], line[160];
    memset(keyraw, 7, sizeof keyraw);
    b64_encode(keyraw, sizeof keyraw, key, sizeof key);
    snprintf(both, sizeof both, "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
    sha1(both, strlen(both), digest);
    b64_encode(digest, sizeof digest, accept, sizeof accept);
    if (!good) accept[0] = accept[0] == 'A' ? 'B' : 'A';
    snprintf(line, sizeof line, "HTTP/1.1 101 Switching Protocols\r\nSec-WebSocket-Accept: %s\r\n\r\n", accept);
    puts_buf(&fake_cm, line);
}

static steam_t S;
static int lib_calls, prof_calls;

static void on_lib(void *u, const library_t *l) { (void)u; (void)l; lib_calls++; }
static void on_prof(void *u, const profile_t *p) { (void)u; (void)p; prof_calls++; }

/* A message from Steam: header (job it answers, its result) and body. */
static void steam_msg(buf_t *out, uint32_t emsg, uint64_t job, int eresult, const buf_t *body)
{
    buf_t h, m;
    buf_init(&h);
    buf_init(&m);
    if (job) pb_fixed64(&h, 11, job);
    pb_sint32(&h, 13, eresult);
    buf_u32le(&m, emsg | 0x80000000u);
    buf_u32le(&m, (uint32_t)h.len);
    buf_put(&m, h.data, h.len);
    buf_put(&m, body->data, body->len);
    ws_frame(out, 0, (uint32_t)m.len, m.data, m.len);
    buf_free(&h);
    buf_free(&m);
}

/* The server list and the handshake: what the fake servers send first. Messages queued after this follow. */
static int prepared;
static void prepare_fake(int good_handshake)
{
    puts_buf(&fake_api, "HTTP/1.0 200 OK\r\n\r\n{\"serverlist\":[{\"endpoint\":\"cm.example:443\"},"
                        "{\"endpoint\":\"evil.example:443\\r\\nX-Injected: 1\"},{\"endpoint\":\"no-port.example\"}]}");
    handshake(good_handshake);
    prepared = 1;
}

static int connect_fake(int good_handshake)
{
    steam_cb cb;
    memset(&cb, 0, sizeof cb);
    cb.library = on_lib;
    cb.profile = on_prof;
    if (!prepared) prepare_fake(good_handshake);
    steam_init(&S, &cb, NULL);
    return steam_connect(&S);
}

static int poll_some(void)
{
    int i, r = 0;
    /* a dropped connection is retried on the next server a few times before it gives up */
    for (i = 0; i < 20 && r == 0; i++) r = steam_poll(&S, 0);
    return r;
}

/* Polls until *count reaches want, or the fake server runs out. */
static void poll_some_until(const int *count, int want)
{
    int i;
    for (i = 0; i < 20 && *count < want; i++)
        if (steam_poll(&S, 0) < 0) break;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "";
    int ok = 0;
    if (!strcmp(mode, "chunk") || !strcmp(mode, "biglen")) {
        static uint8_t rgb[AVATAR_SMALL * AVATAR_SMALL * 3];
        avatar_conn_t ac;
        memset(&ac, 0, sizeof ac);
        puts_buf(&fake_avatar, !strcmp(mode, "chunk")
                                   ? "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n10\r\nAAAAAAAAAAAAAAAA\r\n-2\r\nBBBBBBBB"
                                   : "HTTP/1.1 200 OK\r\nContent-Length: 2000000000\r\n\r\nAAAA");
        ok = avatar_get(&ac, "", AVATAR_SMALL, rgb) < 0; /* refused, not crashed */
        avatar_close(&ac);
    } else if (!strcmp(mode, "multi")) {
        int depth = argc > 2 ? atoi(argv[2]) : 2000, i;
        buf_t inner, next, body;
        buf_init(&inner);
        buf_u32le(&inner, 703u | 0x80000000u); /* a heartbeat: harmless */
        buf_u32le(&inner, 0);
        for (i = 0; i < depth; i++) {
            buf_init(&body);
            buf_init(&next);
            buf_u32le(&body, (uint32_t)inner.len);
            buf_put(&body, inner.data, inner.len);
            buf_u32le(&next, 1u | 0x80000000u); /* Multi */
            buf_u32le(&next, 0);
            pb_bytes(&next, 2, body.data, body.len);
            buf_free(&body);
            buf_free(&inner);
            inner = next;
        }
        if (connect_fake(1) < 0) return 3;
        ws_frame(&fake_cm, 0, (uint32_t)inner.len, inner.data, inner.len);
        poll_some();
        buf_free(&inner);
        ok = S.nservers == 1; /* and the two bad server names were left out */
    } else if (!strcmp(mode, "bomb") && argc > 2) {
        FILE *f = fopen(argv[2], "rb");
        buf_t z, m;
        uint8_t t[4096];
        size_t n;
        if (!f) return 3;
        buf_init(&z);
        buf_init(&m);
        while ((n = fread(t, 1, sizeof t, f)) > 0) buf_put(&z, t, n);
        fclose(f);
        buf_u32le(&m, 1u | 0x80000000u);
        buf_u32le(&m, 0);
        pb_varint(&m, 1, 1000); /* lies about the size, so the declared size alone can't save us */
        pb_bytes(&m, 2, z.data, z.len);
        if (connect_fake(1) < 0) return 3;
        ws_frame(&fake_cm, 0, (uint32_t)m.len, m.data, m.len);
        poll_some();
        buf_free(&z);
        buf_free(&m);
        ok = 1;
    } else if (!strcmp(mode, "bigframe") || !strcmp(mode, "hugeframe")) {
        if (connect_fake(1) < 0) return 3;
        if (!strcmp(mode, "bigframe")) ws_frame(&fake_cm, 0, 0xfffffff8u, "AAAAAAAA", 8);
        else ws_frame(&fake_cm, 1, 16, "AAAAAAAAAAAAAAAA", 16);
        ok = poll_some() < 0; /* the connection is dropped (and no other server answers) */
    } else if (!strcmp(mode, "library")) {
        /* job 1: a list with odd entries; job 2: one with far more games than anyone has */
        const uint64_t who = 0x0110000100000042ull;
        buf_t body, g;
        int i;
        prepare_fake(1);
        buf_init(&body);
        buf_init(&g);
        pb_varint(&g, 1, 440);
        pb_string(&g, 2, "A name much longer than the sixty-three bytes a game_t has room for, cut short");
        pb_varint(&g, 4, 600);
        pb_varint(&g, 3, (uint64_t)(int64_t)-5); /* negative minutes */
        pb_msg(&body, 2, &g);
        g.len = 0;
        pb_varint(&g, 1, 70);                     /* no name */
        pb_msg(&body, 2, &g);
        pb_string(&body, 2, "x");                 /* not a message at all */
        pb_varint(&body, 1, 4000000000u);         /* game_count: a lie, ignored */
        steam_msg(&fake_cm, 147, 1, 1, &body);
        body.len = 0;
        g.len = 0;
        pb_varint(&g, 1, 10);
        for (i = 0; i < STEAM_MAX_GAMES + 1000; i++) pb_msg(&body, 2, &g);
        steam_msg(&fake_cm, 147, 2, 1, &body);
        buf_free(&body);
        buf_free(&g);
        if (connect_fake(1) < 0) return 3;
        S.logged_on = 1;
        S.steamid = who;
        steam_request_library(&S, who);  /* job 1 */
        poll_some_until(&lib_calls, 1);
        ok = lib_calls == 1 && S.library.state == 1 && S.library.ngames == 3 &&
             strlen(S.library.games[0].name) == 63 && S.library.games[0].minutes == 600 &&
             S.library.games[0].minutes_2weeks == 0 && !strcmp(S.library.games[1].name, "App 70");
        if (!ok) printf("first list: calls %d state %d games %d\n", lib_calls, S.library.state, S.library.ngames);
        steam_request_library(&S, who);  /* job 2 */
        poll_some_until(&lib_calls, 2);
        ok = ok && lib_calls == 2 && S.library.ngames == STEAM_MAX_GAMES;
        steam_disconnect(&S);
    } else if (!strcmp(mode, "profile")) {
        const uint64_t who = 0x0110000100000042ull;
        buf_t body;
        prepare_fake(1);
        buf_init(&body);
        pb_varint(&body, 1, 1);
        pb_fixed64(&body, 2, who + 1);                 /* someone else's: ignored */
        pb_string(&body, 4, "Not this one");
        steam_msg(&fake_cm, 7536, 0, 1, &body);
        body.len = 0;
        pb_varint(&body, 1, 1);
        pb_fixed64(&body, 2, who);
        pb_varint(&body, 3, 1700000000u);
        pb_string(&body, 4, "Amy");
        pb_string(&body, 5, "Leeds");
        pb_string(&body, 7, "United Kingdom");
        pb_string(&body, 9, "[b]Hello[/b] from my [url=https://x.example]A1200[/url]");
        steam_msg(&fake_cm, 7536, 0, 1, &body);
        buf_free(&body);
        if (connect_fake(1) < 0) return 3;
        S.logged_on = 1;
        S.steamid = who + 7;
        steam_request_profile(&S, who);
        poll_some_until(&prof_calls, 1);
        ok = prof_calls == 1 && S.profile.state == 1 && !strcmp(S.profile.real_name, "Amy") &&
             !strcmp(S.profile.location, "Leeds, United Kingdom") && S.profile.created == 1700000000u &&
             !strcmp(S.profile.summary, "Hello from my A1200");
        if (!ok) printf("calls %d state %d name '%s' from '%s' about '%s'\n", prof_calls, S.profile.state,
                        S.profile.real_name, S.profile.location, S.profile.summary);
        steam_disconnect(&S);
    } else if (!strcmp(mode, "store")) {
        static store_t st;
        store_list_t l;
        store_app_t a;
        buf_t j;
        char host[96], path[300], *big;
        int i, bad = 0;
        size_t k;
        /* front page: a bad id, a duplicate, a hostile currency, 300 items (cut to 200), a list missing */
        buf_init(&j);
        puts_buf(&j, "{\"specials\":{\"items\":[{\"id\":-5,\"name\":\"neg\"},{\"id\":1e20},"
                     "{\"id\":10,\"name\":\"Ten\",\"discounted\":true,\"discount_percent\":250,\"final_price\":499,\"currency\":\"GBP\"},"
                     "{\"id\":10,\"name\":\"Ten again\"},"
                     "{\"id\":11,\"name\":\"Eleven\",\"final_price\":100,\"currency\":\"\\u001b[31m\"}]},"
                     "\"top_sellers\":{\"items\":[");
        for (i = 0; i < 300; i++) {
            char t[64];
            snprintf(t, sizeof t, "%s{\"id\":%d,\"name\":\"G%d\"}", i ? "," : "", i + 1, i);
            puts_buf(&j, t);
        }
        puts_buf(&j, "]},\"new_releases\":{\"items\":\"not a list\"}}");
        bad += store_parse_featured(&st, (const char *)j.data, j.len) != 0;
        bad += st.lists[STORE_SPECIALS].n != 2 || strcmp(st.lists[STORE_SPECIALS].items[0].price, "4.99 GBP") ||
               st.lists[STORE_SPECIALS].items[0].discount != 0 || st.lists[STORE_SPECIALS].items[1].price[0];
        bad += st.lists[STORE_TOP_SELLERS].n != 200 || st.lists[STORE_NEW_RELEASES].n != 0;
        bad += strcmp(st.currency, "GBP") || strcmp(st.country, "GB");
        if (bad) printf("front page: %d\n", bad);
        /* search: prices only in the front page's currency, packages left out */
        j.len = 0;
        puts_buf(&j, "{\"total\":3,\"items\":[{\"type\":\"app\",\"id\":620,\"name\":\"Portal 2\",\"price\":{\"currency\":\"GBP\","
                     "\"initial\":1000,\"final\":250}},{\"type\":\"app\",\"id\":400,\"name\":\"Portal\",\"price\":{\"currency\":\"USD\","
                     "\"initial\":999,\"final\":999}},{\"type\":\"sub\",\"id\":7,\"name\":\"Pack\"}]}");
        i = store_parse_search(&st, (const char *)j.data, j.len, &l);
        bad += i != 0 || l.n != 2 || strcmp(l.items[0].price, "2.50 GBP") || l.items[0].discount != 75 || l.items[1].price[0];
        store_list_free(&l);
        bad += store_parse_search(&st, "{\"items\":{}}", 12, &l) >= 0;
        if (bad) printf("search: %d (n %d, %s %d)\n", bad, l.n, l.n ? l.items[0].price : "", l.n ? l.items[0].discount : 0);
        /* a game page: a description of 300 KB of HTML (cut to 8 KB), wrong id, failure */
        j.len = 0;
        puts_buf(&j, "{\"620\":{\"success\":true,\"data\":{\"name\":\"Portal 2\",\"type\":\"game\",\"is_free\":false,"
                     "\"price_overview\":{\"currency\":\"EUR\",\"initial\":1999,\"final\":999,\"discount_percent\":50},"
                     "\"developers\":[\"Valve\",\"Also Valve\",7],\"genres\":[{\"description\":\"Action\"},{\"x\":1}],"
                     "\"platforms\":{\"windows\":true,\"mac\":\"yes\",\"linux\":true},\"metacritic\":{\"score\":950},"
                     "\"recommendations\":{\"total\":-4},\"release_date\":{\"coming_soon\":false,\"date\":\"18 Apr, 2011\"},"
                     "\"header_image\":\"https://shared.akamai.steamstatic.com/a/620/header.jpg?t=1\","
                     "\"short_description\":\"Short &amp; sweet\",\"about_the_game\":\"");
        big = malloc(300 * 1024);
        for (k = 0; k + 13 < 300 * 1024; k += 13) memcpy(big + k, "<b>\\u00e9</b>", 13);
        big[k] = 0;
        puts_buf(&j, big);
        free(big);
        puts_buf(&j, "\"}}}");
        i = store_parse_app(620, (const char *)j.data, j.len, &a);
        bad += i != 0 || strcmp(a.price, "9.99 EUR") || strcmp(a.price_before, "19.99 EUR") || a.discount != 50 ||
               strcmp(a.developers, "Valve, Also Valve") || strcmp(a.genres, "Action") ||
               strcmp(a.platforms, "Windows, Linux") || a.metacritic || a.recommendations ||
               !a.about || strlen(a.about) > STORE_ABOUT_MAX || strncmp(a.about, "Short & sweet\n\n\xc3\xa9\xc3\xa9", 19);
        if (bad) printf("game page: %d (%s | %s | %s | %.40s)\n", bad, a.price, a.developers, a.platforms, a.about ? a.about : "-");
        store_app_free(&a);
        bad += store_parse_app(621, (const char *)j.data, j.len, &a) != -1;
        bad += store_parse_app(5, "{\"5\":{\"success\":false}}", 23, &a) != 1;
        buf_free(&j);
        /* picture addresses: only Steam's picture servers, nothing that could change the request */
        bad += store_split_picture_url("https://shared.akamai.steamstatic.com/a/b.jpg?t=1", host, sizeof host, path, sizeof path) != 0 ||
               strcmp(host, "shared.akamai.steamstatic.com") || strcmp(path, "/a/b.jpg?t=1");
        bad += store_split_picture_url("https://evil.example/x.jpg", host, sizeof host, path, sizeof path) == 0;
        bad += store_split_picture_url("https://a.steamstatic.com.evil.example/x", host, sizeof host, path, sizeof path) == 0;
        bad += store_split_picture_url("https://steamstatic.com/x", host, sizeof host, path, sizeof path) == 0;
        bad += store_split_picture_url("http://a.steamstatic.com/x", host, sizeof host, path, sizeof path) == 0;
        bad += store_split_picture_url("https://a.steamstatic.com/x y", host, sizeof host, path, sizeof path) == 0;
        bad += store_split_picture_url("https://a.steamstatic.com/x\r\nHost: evil", host, sizeof host, path, sizeof path) == 0;
        bad += store_split_picture_url("https://a_b.steamstatic.com/x", host, sizeof host, path, sizeof path) == 0;
        store_free(&st);
        ok = !bad;
    } else if (!strcmp(mode, "badaccept")) {
        ok = connect_fake(0) < 0;
    } else {
        return 2;
    }
    puts(ok ? "survived" : "WRONG RESULT");
    return ok ? 0 : 1;
}
