/* Browsing the Steam store: its front-page lists, search, and a game's page. Read-only: nothing here can buy,
 * and nothing needs a sign-in. Uses the store's public JSON (store.steampowered.com/api/...), which Valve does
 * not document; it has been stable for years. Prices are in the currency the store picks for this
 * connection. */
#ifndef SA_STORE_H
#define SA_STORE_H

#include <stddef.h>
#include <stdint.h>

#define STORE_ABOUT_MAX 8192 /* a game's description is cut here: some are very long */

enum { STORE_SPECIALS, STORE_TOP_SELLERS, STORE_NEW_RELEASES, STORE_COMING_SOON, STORE_LISTS };

typedef struct {
    uint32_t appid;
    char name[64];     /* UTF-8 */
    char price[24];    /* "7.99 GBP"; "" = not known (or free, or not out yet) */
    int discount;      /* percent off; 0 = none */
} store_item_t;

typedef struct {
    store_item_t *items;
    int n;
} store_list_t;

typedef struct {
    uint32_t appid;
    char name[64];
    char type[16];             /* "game", "dlc", ... */
    char price[24];            /* "Free", "9.99 USD", or "" */
    char price_before[24];     /* before the discount, when there is one */
    int discount;
    char released[40];         /* as the store writes it: "18 Apr, 2011", "Coming soon" */
    int coming_soon;
    char developers[96], publishers[96], genres[160], platforms[40];
    int metacritic;            /* 0 = none */
    long recommendations;      /* 0 = none */
    char header_url[300];      /* the 460x215 picture */
    char *about;               /* plain text with line breaks, at most STORE_ABOUT_MAX; NULL = none */
} store_app_t;

typedef struct {
    store_list_t lists[STORE_LISTS];
    char currency[8];          /* what the front page charged in; searches show prices only in this */
    char country[4];           /* the country code searches need, from that currency */
} store_t;

/* Fetch the front-page lists into st->lists. 0 = ok. */
int store_featured(store_t *st);
/* Search by name (UTF-8). 0 = ok. */
int store_search(store_t *st, const char *term, store_list_t *out);
/* A game's page. 0 = ok, 1 = no such game on the store (here), -1 = could not get it. */
int store_app(uint32_t appid, store_app_t *out);
/* The game's picture scaled to w x h RGB (w*h*3 bytes). 0 = ok. */
int store_picture(const store_app_t *a, int w, int h, uint8_t *rgb);

void store_list_free(store_list_t *l);
void store_app_free(store_app_t *a);
void store_free(store_t *st);

/* The parsing on its own (the tests feed these replies no server would send). */
int store_parse_featured(store_t *st, const char *json, size_t n);
int store_parse_search(const store_t *st, const char *json, size_t n, store_list_t *out);
int store_parse_app(uint32_t appid, const char *json, size_t n, store_app_t *out);
/* "https://<host>.steamstatic.com/<path>" split into host and path; 0 = ok, -1 for anything else. */
int store_split_picture_url(const char *url, char *host, size_t hn, char *path, size_t pn);

#endif
