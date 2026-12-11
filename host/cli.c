/* PC test program for the Steam core: sign in with a QR code, list friends, chat, in a terminal.
 *   steamyamiga-cli            use the saved sign-in, or a QR code if there is none
 *   steamyamiga-cli qr         sign in with a new QR code (scan it with the Steam app)
 *   steamyamiga-cli forget     remove the saved sign-in
 * Then: /list, /to N (pick friend N), /pic N (draw friend N's picture; /pic me for yours),
 * any other line is sent to the friend you picked, /quit.
 * STEAMY_DEBUG=1 prints every Steam message number to stderr. */
#include "../src/avatar.h"
#include "../src/platform.h"
#include "../src/steam.h"
#include "../src/store.h"
#include "../src/util.h"
#include "../third_party/qrcodegen/qrcodegen.h"

#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static steam_t S;
static avatar_conn_t AC;
static uint64_t chat_with;
static int done, bad_login;

/* Names and chat text come from other people: a terminal acts on escape sequences, so control characters
 * (and UTF-8's C1 controls, U+0080 to U+009F) are shown as '?'. Good for four uses in one printf. */
static const char *safe(const char *s)
{
    static char bufs[4][1200];
    static int turn;
    char *out = bufs[turn++ & 3];
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)s;
    for (; *p && o + 1 < sizeof bufs[0]; p++) {
        if (*p < 0x20 || *p == 0x7f) out[o++] = '?';
        else if (*p == 0xc2 && p[1] >= 0x80 && p[1] < 0xa0) { out[o++] = '?'; p++; }
        else out[o++] = (char)*p;
    }
    out[o] = 0;
    return out;
}

static const char *state_name(int st)
{
    static const char *n[] = {"offline", "online", "busy", "away", "snooze", "trade", "play", "invisible"};
    return st >= 0 && st < 8 ? n[st] : "?";
}

static void on_status(void *u, const char *t) { (void)u; printf("* %s\n", safe(t)); }

static void on_qr(void *u, const char *url)
{
    uint8_t q[qrcodegen_BUFFER_LEN_MAX], tmp[qrcodegen_BUFFER_LEN_MAX];
    int size, x, y;
    (void)u;
    if (!qrcodegen_encodeText(url, tmp, q, qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                              qrcodegen_Mask_AUTO, 1))
        return;
    size = qrcodegen_getSize(q);
    /* two rows per text line, with a quiet border */
    for (y = -2; y < size + 2; y += 2) {
        for (x = -2; x < size + 2; x++) {
            int top = qrcodegen_getModule(q, x, y), bot = qrcodegen_getModule(q, x, y + 1);
            fputs(top && bot ? " " : top ? "\xe2\x96\x84" : bot ? "\xe2\x96\x80" : "\xe2\x96\x88", stdout);
        }
        putchar('\n');
    }
    printf("(%s)\n", safe(url));
}

static void list_friends(void)
{
    int i;
    for (i = 0; i < S.nfriends; i++) {
        friend_t *f = &S.friends[i];
        if (f->relationship != 3) continue;
        printf("%3d  %-24s %-8s %s%s\n", i, f->name[0] ? safe(f->name) : "(loading)", state_name(f->state),
               f->game[0] ? "playing " : "", safe(f->game));
    }
}

/* Draws a picture with 24-bit colour half blocks: two pixel rows per text line. */
static void draw_picture(const friend_t *f)
{
    uint8_t rgb[AVATAR_SMALL * AVATAR_SMALL * 3];
    char path[600];
    FILE *ppm;
    int x, y;
    if (avatar_get(&AC, f->avatar, AVATAR_SMALL, rgb) < 0) {
        printf("* Could not get the picture (%s)\n", plat_error());
        return;
    }
    for (y = 0; y < AVATAR_SMALL; y += 2) {
        for (x = 0; x < AVATAR_SMALL; x++) {
            const uint8_t *t = rgb + (y * AVATAR_SMALL + x) * 3, *b = t + AVATAR_SMALL * 3;
            printf("\x1b[38;2;%d;%d;%dm\x1b[48;2;%d;%d;%dm\xe2\x96\x80", t[0], t[1], t[2], b[0], b[1], b[2]);
        }
        printf("\x1b[0m\n");
    }
    snprintf(path, sizeof path, "%savatar.ppm", plat_data_dir());
    if ((ppm = fopen(path, "wb"))) {
        fprintf(ppm, "P6\n%d %d\n255\n", AVATAR_SMALL, AVATAR_SMALL);
        fwrite(rgb, 1, sizeof rgb, ppm);
        fclose(ppm);
        printf("* %s (picture %s), also saved as %s\n", safe(f->name), f->avatar[0] ? f->avatar : "default", path);
    }
}

static int by_minutes(const void *a, const void *b)
{
    const game_t *x = a, *y = b;
    return x->minutes < y->minutes ? 1 : x->minutes > y->minutes ? -1 : strcmp(x->name, y->name);
}

static void on_library(void *u, const library_t *l)
{
    friend_t *f = steam_friend(&S, l->id);
    unsigned long total = 0;
    int i;
    (void)u;
    if (l->state < 0) {
        printf("* Steam wouldn't show %s's games (they may be private)\n", f ? safe(f->name) : "these");
        return;
    }
    /* sorted by time played; a copy, so the library stays in Steam's order */
    {
        game_t *g = malloc(sizeof *g * (size_t)(l->ngames + 1));
        if (!g) return;
        memcpy(g, l->games, sizeof *g * (size_t)l->ngames);
        qsort(g, (size_t)l->ngames, sizeof *g, by_minutes);
        for (i = 0; i < l->ngames; i++) {
            total += g[i].minutes;
            printf("%7lu h  %s\n", (unsigned long)(g[i].minutes / 60), safe(g[i].name));
        }
        free(g);
    }
    printf("* %s: %d games, %lu hours played\n", f && f->name[0] ? safe(f->name) : "?", l->ngames, total / 60);
}

static void on_profile(void *u, const profile_t *p)
{
    static const char *mon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    friend_t *f = steam_friend(&S, p->id);
    int y, m, d;
    (void)u;
    if (p->state < 0) {
        printf("* Steam wouldn't show this profile (it may be private)\n");
        return;
    }
    printf("* Profile of %s\n", f && f->name[0] ? safe(f->name) : "?");
    if (p->real_name[0]) printf("  Real name:    %s\n", safe(p->real_name));
    if (p->location[0]) printf("  From:         %s\n", safe(p->location));
    if (p->headline[0]) printf("  Headline:     %s\n", safe(p->headline));
    if (p->created) {
        unix_date(p->created, &y, &m, &d);
        printf("  Member since: %d %s %d\n", d, mon[m - 1], y);
    }
    if (f && f->last_online && f->state == PS_OFFLINE) {
        unix_date(f->last_online, &y, &m, &d);
        printf("  Last online:  %d %s %d\n", d, mon[m - 1], y);
    }
    if (p->summary[0]) {
        /* line by line: safe() would turn the line breaks into '?' */
        char line[2048];
        const char *s = p->summary;
        printf("  About:\n");
        while (*s) {
            size_t n = strcspn(s, "\n");
            snprintf(line, sizeof line, "%.*s", (int)n, s);
            line[strcspn(line, "\r")] = 0;
            printf("    %s\n", safe(line));
            s += n;
            if (*s) s++;
        }
    }
}

/* "me", or a number from /list */
static uint64_t who(const char *arg)
{
    int i;
    while (*arg == ' ') arg++;
    if (!*arg || !strcmp(arg, "me")) return S.steamid;
    i = atoi(arg);
    return i >= 0 && i < S.nfriends ? S.friends[i].id : 0;
}

static store_t ST;
static store_list_t last_list; /* what /store or /find showed last: /app takes a number from it */

static void print_list(const store_list_t *l)
{
    int i;
    for (i = 0; i < l->n; i++) {
        const store_item_t *it = &l->items[i];
        char disc[8] = "";
        if (it->discount) snprintf(disc, sizeof disc, "-%d%%", it->discount);
        printf("%3d  %-44s %12s %5s\n", i, safe(it->name), safe(it->price), disc);
    }
    if (!l->n) printf("* Nothing found\n");
}

static void copy_list(const store_list_t *from)
{
    store_list_free(&last_list);
    if (!from->n) return;
    last_list.items = malloc(sizeof *last_list.items * (size_t)from->n);
    if (!last_list.items) return;
    memcpy(last_list.items, from->items, sizeof *last_list.items * (size_t)from->n);
    last_list.n = from->n;
}

static void store_cmd(const char *arg)
{
    static const char *const names[STORE_LISTS] = {"specials", "top", "new", "soon"};
    int k;
    while (*arg == ' ') arg++;
    for (k = 0; k < STORE_LISTS && strcmp(arg, names[k]); k++) {}
    if (k == STORE_LISTS) k = STORE_SPECIALS;
    if (!ST.lists[k].n && store_featured(&ST) < 0) {
        printf("* Could not reach the store (%s)\n", plat_error());
        return;
    }
    print_list(&ST.lists[k]);
    copy_list(&ST.lists[k]);
    printf("* /store specials|top|new|soon, /find NAME, /app N (from this list) or /app #APPID\n");
}

static void find_cmd(const char *term)
{
    store_list_t l;
    while (*term == ' ') term++;
    if (!*term) return;
    if (store_search(&ST, term, &l) < 0) {
        printf("* Search failed (%s)\n", plat_error());
        return;
    }
    print_list(&l);
    copy_list(&l);
    store_list_free(&l);
}

static void app_cmd(const char *arg)
{
    static uint8_t rgb[92 * 44 * 3];
    store_app_t a;
    uint32_t id;
    int r, x, y;
    while (*arg == ' ') arg++;
    if (*arg == '#') id = (uint32_t)strtoul(arg + 1, NULL, 10);
    else {
        int i = atoi(arg);
        id = i >= 0 && i < last_list.n ? last_list.items[i].appid : 0;
    }
    if (!id) {
        printf("* Which game? /app N from the last list, or /app #APPID\n");
        return;
    }
    r = store_app(id, &a);
    if (r != 0) {
        printf(r > 0 ? "* Not on the store here\n" : "* Could not get it (%s)\n", plat_error());
        return;
    }
    if (store_picture(&a, 92, 44, rgb) == 0) {
        for (y = 0; y < 44; y += 2) {
            for (x = 0; x < 92; x++) {
                const uint8_t *t = rgb + (y * 92 + x) * 3, *b = t + 92 * 3;
                printf("\x1b[38;2;%d;%d;%dm\x1b[48;2;%d;%d;%dm\xe2\x96\x80", t[0], t[1], t[2], b[0], b[1], b[2]);
            }
            printf("\x1b[0m\n");
        }
    }
    printf("%s  (%s %lu)\n", safe(a.name), safe(a.type), (unsigned long)a.appid);
    if (a.price[0]) {
        if (a.discount) printf("  Price:      %s, was %s (-%d%%)\n", safe(a.price), safe(a.price_before), a.discount);
        else printf("  Price:      %s\n", safe(a.price));
    }
    if (a.released[0]) printf("  Released:   %s%s\n", safe(a.released), a.coming_soon ? " (coming soon)" : "");
    if (a.developers[0]) printf("  Developer:  %s\n", safe(a.developers));
    if (a.publishers[0]) printf("  Publisher:  %s\n", safe(a.publishers));
    if (a.genres[0]) printf("  Genres:     %s\n", safe(a.genres));
    if (a.platforms[0]) printf("  Platforms:  %s\n", safe(a.platforms));
    if (a.metacritic) printf("  Metacritic: %d\n", a.metacritic);
    if (a.recommendations) printf("  Recommended by %ld players\n", a.recommendations);
    if (a.about) {
        char line[2048];
        const char *p = a.about;
        printf("\n");
        while (*p) {
            size_t n = strcspn(p, "\n");
            snprintf(line, sizeof line, "%.*s", (int)n, p);
            printf("  %s\n", safe(line));
            p += n;
            if (*p) p++;
        }
    }
    store_app_free(&a);
}

static void on_logged_on(void *u, int e)
{
    (void)u;
    if (e == 1) printf("* Signed in as %s. /list shows friends; /profile and /games take me or a number.\n", safe(S.account));
    else bad_login = 1;
}

static void on_friends(void *u) { (void)u; }

static void on_message(void *u, uint64_t from, const char *text, int echo)
{
    friend_t *f = steam_friend(&S, from);
    (void)u;
    printf("%s%s: %s\n", echo ? "(you, to) " : "", f && f->name[0] ? safe(f->name) : "?", safe(text));
}

static void on_typing(void *u, uint64_t from) { (void)u; (void)from; }

static void on_disc(void *u, const char *why)
{
    (void)u;
    printf("* %s\n", safe(why));
    done = 1;
}

static void command(char *line)
{
    line[strcspn(line, "\r\n")] = 0;
    if (!strcmp(line, "/quit")) {
        done = 1;
    } else if (!strcmp(line, "/list")) {
        list_friends();
    } else if (!strcmp(line, "/pic me")) {
        draw_picture(&S.me);
    } else if (!strncmp(line, "/pic ", 5)) {
        int i = atoi(line + 5);
        if (i >= 0 && i < S.nfriends) draw_picture(&S.friends[i]);
    } else if (!strncmp(line, "/games", 6) || !strncmp(line, "/profile", 8)) {
        uint64_t id = who(line + (line[1] == 'g' ? 6 : 8));
        if (!id) printf("* Who? /games or /profile, then me or a number from /list\n");
        else if (line[1] == 'g') steam_request_library(&S, id);
        else steam_request_profile(&S, id);
    } else if (!strncmp(line, "/store", 6)) {
        store_cmd(line + 6);
    } else if (!strncmp(line, "/find ", 6)) {
        find_cmd(line + 6);
    } else if (!strncmp(line, "/app ", 5)) {
        app_cmd(line + 5);
    } else if (!strncmp(line, "/to ", 4)) {
        int i = atoi(line + 4);
        if (i >= 0 && i < S.nfriends) {
            chat_with = S.friends[i].id;
            printf("* Talking to %s\n", safe(S.friends[i].name));
        }
    } else if (line[0] && chat_with) {
        steam_send_message(&S, chat_with, line);
    } else if (line[0]) {
        printf("* Pick a friend first: /list then /to N\n");
    }
}

int main(int argc, char **argv)
{
    steam_cb cb = {on_status, on_qr, on_logged_on, on_friends, on_message, on_typing, on_disc, on_library, on_profile};
    const char *mode = argc > 1 ? argv[1] : "";

    setvbuf(stdout, NULL, _IONBF, 0);
    if (plat_init() < 0) return 1;
    steam_init(&S, &cb, NULL);
    if (!strcmp(mode, "forget")) {
        steam_forget_login(&S);
        printf("Saved sign-in removed.\n");
        return 0;
    }
    if (!strcmp(mode, "store")) { /* the store needs no sign-in */
        char line[1024];
        printf("* Store only. /store, /find NAME, /app N, /quit\n");
        while (!done && fgets(line, sizeof line, stdin)) command(line);
        store_free(&ST);
        plat_shutdown();
        return 0;
    }
    if (steam_connect(&S) < 0) return 1;
    if (strcmp(mode, "qr") && steam_have_saved_login(&S)) steam_login_saved(&S);
    else steam_login_qr(&S);
    while (!done && !bad_login) {
        struct pollfd pf;
        if (steam_poll(&S, 100) < 0) break;
        pf.fd = 0;
        pf.events = POLLIN;
        if (poll(&pf, 1, 0) > 0) {
            char line[1024];
            if (!fgets(line, sizeof line, stdin)) break;
            command(line);
        }
    }
    avatar_close(&AC);
    steam_disconnect(&S);
    plat_shutdown();
    return bad_login ? 2 : 0;
}
