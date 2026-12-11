#include "store.h"
#include "avatar.h"
#include "json.h"
#include "net.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HOST "store.steampowered.com"
#define MAX_ITEMS 200 /* per list; the store sends 10 to 50 */

/* ---------- fetching ---------- */

/* GET a store reply, unpacked if the server gzipped it (it sometimes does, unasked), NUL-terminated. */
static int get_json(const char *path, buf_t *out)
{
    buf_t raw;
    int st;
    buf_init(&raw);
    st = https_get(HOST, path, &raw);
    if (st != 200) {
        if (st > 0) plat_set_error("the store answered %d", st);
        buf_free(&raw);
        return -1;
    }
    if (raw.len >= 2 && raw.data[0] == 0x1f && raw.data[1] == 0x8b) {
        out->limit = 1024u * 1024u;
        if (gunzip(raw.data, raw.len, out) < 0) {
            plat_set_error("a packed reply that would not unpack");
            buf_free(&raw);
            buf_free(out);
            return -1;
        }
        buf_free(&raw);
    } else {
        *out = raw;
    }
    out->limit = 0;
    buf_u8(out, 0);
    if (out->oom) {
        plat_set_error("out of memory");
        buf_free(out);
        return -1;
    }
    out->len--;
    return 0;
}

/* ---------- small helpers ---------- */

static void get_str(json_t obj, const char *key, char *out, size_t n)
{
    json_t v;
    if (n) out[0] = 0;
    if (json_get(obj, key, &v)) json_str(v, out, n);
}

static long get_int(json_t obj, const char *key, long dflt)
{
    json_t v;
    return json_get(obj, key, &v) ? json_int(v, dflt) : dflt;
}

static int get_bool(json_t obj, const char *key)
{
    json_t v;
    return json_get(obj, key, &v) && json_bool(v);
}

/* "ABC" and nothing odd: a currency code is printed as it is */
static void get_code(json_t obj, const char *key, char *out, size_t n)
{
    size_t i;
    get_str(obj, key, out, n);
    for (i = 0; out[i]; i++)
        if (out[i] < 'A' || out[i] > 'Z') {
            out[0] = 0;
            return;
        }
}

/* 799, "GBP" -> "7.99 GBP". Steam gives every currency in hundredths. */
static void fmt_price(long cents, const char *cur, char *out, size_t n)
{
    if (cents <= 0 || !cur[0]) {
        out[0] = 0;
        return;
    }
    snprintf(out, n, "%ld.%02ld %s", cents / 100, cents % 100, cur);
}

static void add_joined(char *dst, size_t dn, const char *part)
{
    size_t have = strlen(dst);
    if (!part[0] || have + 1 >= dn) return;
    snprintf(dst + have, dn - have, "%s%s", have ? ", " : "", part);
}

/* A list item from the front page or from a search. */
static int push(store_list_t *l, const store_item_t *it)
{
    store_item_t *n;
    if (l->n >= MAX_ITEMS) return -1;
    n = realloc(l->items, sizeof *n * (size_t)(l->n + 1));
    if (!n) return -1;
    l->items = n;
    l->items[l->n++] = *it;
    return 0;
}

/* ---------- the front page ---------- */

static const struct {
    const char *cur, *cc;
} COUNTRY[] = {
    {"USD", "US"}, {"GBP", "GB"}, {"EUR", "DE"}, {"CAD", "CA"}, {"AUD", "AU"}, {"NZD", "NZ"}, {"JPY", "JP"},
    {"CNY", "CN"}, {"RUB", "RU"}, {"BRL", "BR"}, {"PLN", "PL"}, {"CHF", "CH"}, {"NOK", "NO"}, {"INR", "IN"},
    {"KRW", "KR"}, {"MXN", "MX"}, {"IDR", "ID"}, {"MYR", "MY"}, {"PHP", "PH"}, {"SGD", "SG"}, {"THB", "TH"},
    {"VND", "VN"}, {"ZAR", "ZA"}, {"UAH", "UA"}, {"CLP", "CL"}, {"PEN", "PE"}, {"COP", "CO"}, {"HKD", "HK"},
    {"TWD", "TW"}, {"SAR", "SA"}, {"AED", "AE"}, {"ILS", "IL"}, {"KZT", "KZ"}, {"KWD", "KW"}, {"QAR", "QA"},
    {"CRC", "CR"}, {"UYU", "UY"}, {NULL, NULL},
};

int store_parse_featured(store_t *st, const char *text, size_t n)
{
    static const char *const keys[STORE_LISTS] = {"specials", "top_sellers", "new_releases", "coming_soon"};
    json_t doc = json_doc(text, n), cat, items, it;
    json_iter_t iter;
    int k, i, got = 0;
    for (k = 0; k < STORE_LISTS; k++) {
        store_list_free(&st->lists[k]);
        if (!json_get(doc, keys[k], &cat) || !json_get(cat, "items", &items)) continue;
        got++;
        json_iter(items, &iter);
        while (json_next(&iter, NULL, &it)) {
            store_item_t si;
            char cur[8];
            long id = get_int(it, "id", 0);
            if (id <= 0 || id > 0x7fffffffL) continue;
            memset(&si, 0, sizeof si);
            si.appid = (uint32_t)id;
            get_str(it, "name", si.name, sizeof si.name);
            get_code(it, "currency", cur, sizeof cur);
            fmt_price(get_int(it, "final_price", 0), cur, si.price, sizeof si.price);
            if (get_bool(it, "discounted")) {
                long d = get_int(it, "discount_percent", 0);
                si.discount = d > 0 && d <= 100 ? (int)d : 0;
            }
            if (cur[0] && !st->currency[0]) snprintf(st->currency, sizeof st->currency, "%s", cur);
            /* the same game can be in a list twice (a bundle and the game) */
            for (i = 0; i < st->lists[k].n && st->lists[k].items[i].appid != si.appid; i++) {}
            if (i == st->lists[k].n) push(&st->lists[k], &si);
        }
    }
    if (!got) return -1;
    strcpy(st->country, "US");
    for (i = 0; COUNTRY[i].cur; i++)
        if (!strcmp(COUNTRY[i].cur, st->currency)) strcpy(st->country, COUNTRY[i].cc);
    return 0;
}

int store_featured(store_t *st)
{
    buf_t b;
    int r;
    buf_init(&b);
    if (get_json("/api/featuredcategories?l=english", &b) < 0) return -1;
    r = store_parse_featured(st, (const char *)b.data, b.len);
    if (r < 0) plat_set_error("the store's front page made no sense");
    buf_free(&b);
    return r;
}

/* ---------- search ---------- */

int store_parse_search(const store_t *st, const char *text, size_t n, store_list_t *out)
{
    json_t doc = json_doc(text, n), items, it, price;
    json_iter_t iter;
    memset(out, 0, sizeof *out);
    if (!json_get(doc, "items", &items) || json_type(items) != '[') return -1;
    json_iter(items, &iter);
    while (json_next(&iter, NULL, &it)) {
        store_item_t si;
        char type[16];
        long id = get_int(it, "id", 0);
        get_str(it, "type", type, sizeof type);
        if (id <= 0 || id > 0x7fffffffL || strcmp(type, "app")) continue; /* bundles and packages have no page here */
        memset(&si, 0, sizeof si);
        si.appid = (uint32_t)id;
        get_str(it, "name", si.name, sizeof si.name);
        if (json_get(it, "price", &price)) {
            char cur[8];
            long fin = get_int(price, "final", 0), ini = get_int(price, "initial", 0);
            get_code(price, "currency", cur, sizeof cur);
            if (!strcmp(cur, st->currency)) { /* a price in another currency would only mislead */
                fmt_price(fin, cur, si.price, sizeof si.price);
                if (ini > fin && fin > 0) si.discount = (int)(100 - fin * 100 / ini);
            }
        }
        push(out, &si);
    }
    return 0;
}

int store_search(store_t *st, const char *term, store_list_t *out)
{
    char path[512], enc[3 * 120 + 1];
    size_t o = 0;
    buf_t b;
    int r;
    memset(out, 0, sizeof *out);
    if (!st->country[0] && store_featured(st) < 0) return -1; /* to learn the currency */
    for (; *term && o + 4 < sizeof enc && o < 3 * 100; term++) {
        unsigned char c = (unsigned char)*term;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.')
            enc[o++] = (char)c;
        else o += (size_t)snprintf(enc + o, sizeof enc - o, "%%%02X", c);
    }
    enc[o] = 0;
    snprintf(path, sizeof path, "/api/storesearch/?term=%s&l=english&cc=%s", enc, st->country);
    buf_init(&b);
    if (get_json(path, &b) < 0) return -1;
    r = store_parse_search(st, (const char *)b.data, b.len, out);
    if (r < 0) plat_set_error("the store's search made no sense");
    buf_free(&b);
    return r;
}

/* ---------- a game's page ---------- */

int store_parse_app(uint32_t appid, const char *text, size_t n, store_app_t *out)
{
    json_t doc = json_doc(text, n), entry, d, v, x;
    json_iter_t iter;
    char key[16], cur[8];
    size_t len;
    memset(out, 0, sizeof *out);
    snprintf(key, sizeof key, "%lu", (unsigned long)appid);
    if (!json_get(doc, key, &entry)) return -1;
    if (!get_bool(entry, "success") || !json_get(entry, "data", &d) || json_type(d) != '{') return 1;
    out->appid = appid;
    get_str(d, "name", out->name, sizeof out->name);
    get_str(d, "type", out->type, sizeof out->type);
    get_str(d, "header_image", out->header_url, sizeof out->header_url);
    if (get_bool(d, "is_free")) strcpy(out->price, "Free");
    if (json_get(d, "price_overview", &v)) {
        long fin = get_int(v, "final", 0), ini = get_int(v, "initial", 0), disc = get_int(v, "discount_percent", 0);
        get_code(v, "currency", cur, sizeof cur);
        fmt_price(fin, cur, out->price, sizeof out->price);
        if (disc > 0 && disc <= 100 && ini > fin) {
            out->discount = (int)disc;
            fmt_price(ini, cur, out->price_before, sizeof out->price_before);
        }
    }
    if (json_get(d, "release_date", &v)) {
        get_str(v, "date", out->released, sizeof out->released);
        out->coming_soon = get_bool(v, "coming_soon");
    }
    if (json_get(d, "developers", &v)) {
        json_iter(v, &iter);
        while (json_next(&iter, NULL, &x)) {
            char part[64];
            json_str(x, part, sizeof part);
            add_joined(out->developers, sizeof out->developers, part);
        }
    }
    if (json_get(d, "publishers", &v)) {
        json_iter(v, &iter);
        while (json_next(&iter, NULL, &x)) {
            char part[64];
            json_str(x, part, sizeof part);
            add_joined(out->publishers, sizeof out->publishers, part);
        }
    }
    if (json_get(d, "genres", &v)) {
        json_iter(v, &iter);
        while (json_next(&iter, NULL, &x)) {
            char part[64];
            get_str(x, "description", part, sizeof part);
            add_joined(out->genres, sizeof out->genres, part);
        }
    }
    if (json_get(d, "platforms", &v)) {
        if (get_bool(v, "windows")) add_joined(out->platforms, sizeof out->platforms, "Windows");
        if (get_bool(v, "mac")) add_joined(out->platforms, sizeof out->platforms, "Mac");
        if (get_bool(v, "linux")) add_joined(out->platforms, sizeof out->platforms, "Linux");
    }
    if (json_get(d, "metacritic", &v)) {
        long m = get_int(v, "score", 0);
        out->metacritic = m > 0 && m <= 100 ? (int)m : 0;
    }
    if (json_get(d, "recommendations", &v)) {
        long r = get_int(v, "total", 0);
        out->recommendations = r > 0 ? r : 0;
    }
    /* the short description, then the long one, as plain text */
    {
        json_t sd, ab;
        int have_sd = json_get(d, "short_description", &sd), have_ab = json_get(d, "about_the_game", &ab);
        size_t ls = have_sd ? json_str(sd, NULL, 0) : 0, la = have_ab ? json_str(ab, NULL, 0) : 0;
        char *t = malloc(ls + la + 3);
        if (t) {
            t[0] = 0;
            if (ls) json_str(sd, t, ls + 1);
            len = strlen(t);
            if (la) {
                if (len) { strcpy(t + len, "\n\n"); len += 2; }
                json_str(ab, t + len, la + 1);
            }
            html_to_text(t);
            len = strlen(t);
            if (len > STORE_ABOUT_MAX) {
                len = STORE_ABOUT_MAX;
                while (len && ((unsigned char)t[len] & 0xc0) == 0x80) len--; /* not in the middle of a character */
                t[len] = 0;
            }
            /* a copy of just the text: the long description can be many times longer in HTML */
            if (len && (out->about = malloc(len + 1))) memcpy(out->about, t, len + 1);
            free(t);
        }
    }
    return 0;
}

int store_app(uint32_t appid, store_app_t *out)
{
    char path[256];
    buf_t b;
    int r;
    memset(out, 0, sizeof *out);
    snprintf(path, sizeof path,
             "/api/appdetails?appids=%lu&l=english&filters=basic,price_overview,genres,release_date,platforms,"
             "metacritic,developers,publishers,recommendations",
             (unsigned long)appid);
    buf_init(&b);
    if (get_json(path, &b) < 0) return -1;
    r = store_parse_app(appid, (const char *)b.data, b.len, out);
    if (r < 0) plat_set_error("the store's game page made no sense");
    buf_free(&b);
    return r;
}

/* ---------- the picture ---------- */

int store_split_picture_url(const char *url, char *host, size_t hn, char *path, size_t pn)
{
    static const char *const ok_hosts[] = {".steamstatic.com", ".steampowered.com", NULL};
    const char *h, *slash, *p;
    size_t n;
    int i, good = 0;
    if (strncmp(url, "https://", 8)) return -1;
    h = url + 8;
    slash = strchr(h, '/');
    if (!slash) return -1;
    n = (size_t)(slash - h);
    if (n == 0 || n >= hn) return -1;
    for (p = h; p < slash; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '-')) return -1;
    for (i = 0; ok_hosts[i]; i++) {
        size_t k = strlen(ok_hosts[i]);
        if (n > k && !memcmp(slash - k, ok_hosts[i], k)) good = 1;
    }
    if (!good) return -1;
    for (p = slash; *p; p++)
        if ((unsigned char)*p < 0x21 || (unsigned char)*p > 0x7e) return -1; /* nothing that could end the request line */
    if (strlen(slash) >= pn) return -1;
    memcpy(host, h, n);
    host[n] = 0;
    strcpy(path, slash);
    return 0;
}

int store_picture(const store_app_t *a, int w, int h, uint8_t *rgb)
{
    char host[96], path[300];
    buf_t jpg;
    int r;
    if (store_split_picture_url(a->header_url, host, sizeof host, path, sizeof path) < 0) {
        plat_set_error("no picture");
        return -1;
    }
    buf_init(&jpg);
    r = https_get(host, path, &jpg) == 200 ? jpeg_decode(jpg.data, jpg.len, w, h, rgb) : -1;
    buf_free(&jpg);
    return r;
}

/* ---------- freeing ---------- */

void store_list_free(store_list_t *l)
{
    free(l->items);
    l->items = NULL;
    l->n = 0;
}

void store_app_free(store_app_t *a)
{
    free(a->about);
    a->about = NULL;
}

void store_free(store_t *st)
{
    int k;
    for (k = 0; k < STORE_LISTS; k++) store_list_free(&st->lists[k]);
}
