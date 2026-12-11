/* The store window (the front page's lists, and search) and a game's page. Browsing only: there is no way to
 * buy anything from here. Works without signing in. */
#include <exec/memory.h>
#include <libraries/gadtools.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/gadtools.h>
#include <proto/graphics.h>
#include <clib/alib_protos.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/store.h"
#include "../src/util.h"
#include "gui.h"
#include "pics.h"

#define NAME_CHARS 28      /* on a list line: name, price, discount */
#define PRICE_CHARS 11
#define PIC_W 184          /* the 460x215 picture: 184 wide, 43 lines high on a hi-res screen looks right */
#define PIC_H 43
#define SIDE_CHARS 26      /* letters right of the picture */

enum { SG_SHOW = 1, SG_FIND, SG_LIST };
enum { SHOW_SEARCH = STORE_LISTS }; /* after the four front-page lists */

typedef struct {
    struct Node node;
    char text[V_CHARS + 1];
} snode_t;

static store_t ST;
static store_list_t found;  /* the last search */
static int show = STORE_SPECIALS, have_front;
static view_t sw;           /* the store window */
static struct Gadget *g_show, *g_find, *g_note;
static snode_t *snodes;
static char note[80];
static STRPTR show_labels[] = {(STRPTR) "Specials", (STRPTR) "Top sellers", (STRPTR) "New releases",
                               (STRPTR) "Coming soon", (STRPTR) "Search results", NULL};

static view_t gw;           /* a game's page */
static store_app_t app;
static uint8_t pic[PIC_W * PIC_H];
static int have_pic;

/* ---------------- shared ---------------- */

static void busy(int on)
{
    set_busy(on);
    if (sw.w) SetWindowPointer(sw.w, WA_BusyPointer, on, TAG_DONE);
    if (gw.w) SetWindowPointer(gw.w, WA_BusyPointer, on, TAG_DONE);
}

static void set_note(const char *t)
{
    snprintf(note, sizeof note, "%s", t);
    if (sw.w) GT_SetGadgetAttrs(g_note, sw.w, NULL, GTTX_Text, (ULONG)note, TAG_DONE);
}

static const store_list_t *shown(void)
{
    return show == SHOW_SEARCH ? &found : &ST.lists[show];
}

/* ---------------- the store window ---------------- */

static void rebuild_store(void)
{
    const store_list_t *l = shown();
    int i;
    if (!sw.w) return;
    GT_SetGadgetAttrs(sw.lv, sw.w, NULL, GTLV_Labels, ~0UL, TAG_DONE);
    NewList(&sw.lines);
    free(snodes);
    snodes = l->n ? calloc((size_t)l->n, sizeof *snodes) : NULL;
    for (i = 0; snodes && i < l->n; i++) {
        const store_item_t *it = &l->items[i];
        char name[64], price[24], disc[8] = "";
        utf8_to_latin1(it->name, name, sizeof name);
        name[NAME_CHARS] = 0;
        utf8_to_latin1(it->price, price, sizeof price);
        if (it->discount) snprintf(disc, sizeof disc, "-%d%%", it->discount);
        snprintf(snodes[i].text, sizeof snodes[i].text, "%-*s %*s %5s", NAME_CHARS, name, PRICE_CHARS, price, disc);
        snodes[i].node.ln_Name = snodes[i].text;
        AddTail(&sw.lines, &snodes[i].node);
    }
    GT_SetGadgetAttrs(sw.lv, sw.w, NULL, GTLV_Labels, (ULONG)&sw.lines, GTLV_Top, 0, GTLV_Selected, ~0UL, TAG_DONE);
    GT_SetGadgetAttrs(g_show, sw.w, NULL, GTCY_Active, show, TAG_DONE);
    if (show == SHOW_SEARCH && !found.n) set_note("Nothing found. Type a name in Find and press Return.");
    else if (!l->n) set_note("Nothing here");
    else set_note("Click a game to see its page. Prices as the store gives them here.");
}

static void load_front(void)
{
    char t[120];
    busy(1);
    set_note("Asking the store...");
    if (store_featured(&ST) == 0) have_front = 1;
    else {
        snprintf(t, sizeof t, "Could not reach the store (%s)", plat_error());
        set_note(t);
    }
    busy(0);
    if (have_front) rebuild_store();
}

static void search(const char *latin1)
{
    char term[256], t[120];
    if (!latin1[0]) return;
    latin1_to_utf8(latin1, term, sizeof term);
    store_list_free(&found);
    busy(1);
    set_note("Searching...");
    if (store_search(&ST, term, &found) < 0) {
        snprintf(t, sizeof t, "Search failed (%s)", plat_error());
        busy(0);
        show = SHOW_SEARCH;
        rebuild_store();
        set_note(t);
        return;
    }
    busy(0);
    show = SHOW_SEARCH;
    rebuild_store();
}

void store_open(void)
{
    if (!sw.w) {
        struct NewGadget ng;
        struct Gadget *g;
        NewList(&sw.lines);
        snprintf(sw.title, sizeof sw.title, "Steam store");
        snprintf(note, sizeof note, " ");
        g = CreateContext(&sw.glist);
        memset(&ng, 0, sizeof ng);
        ng.ng_TextAttr = &topaz8;
        ng.ng_VisualInfo = vi;
        ng.ng_LeftEdge = wleft() + 48; ng.ng_TopEdge = wtop() + 2; ng.ng_Width = 150; ng.ng_Height = 14;
        ng.ng_GadgetText = (STRPTR) "Show";
        ng.ng_Flags = PLACETEXT_LEFT;
        ng.ng_GadgetID = SG_SHOW;
        g = g_show = CreateGadget(CYCLE_KIND, g, &ng, GTCY_Labels, (ULONG)show_labels, GTCY_Active, show, TAG_DONE);
        ng.ng_LeftEdge = wleft() + 248; ng.ng_Width = V_W - 256;
        ng.ng_GadgetText = (STRPTR) "Find";
        ng.ng_GadgetID = SG_FIND;
        g = g_find = CreateGadget(STRING_KIND, g, &ng, GTST_MaxChars, 60, TAG_DONE);
        ng.ng_LeftEdge = wleft() + 8; ng.ng_TopEdge = wtop() + 20; ng.ng_Width = V_W - 16; ng.ng_Height = V_H - 40;
        ng.ng_GadgetText = NULL;
        ng.ng_Flags = 0;
        ng.ng_GadgetID = SG_LIST;
        g = sw.lv = CreateGadget(LISTVIEW_KIND, g, &ng, GTLV_Labels, (ULONG)&sw.lines, TAG_DONE);
        ng.ng_TopEdge = wtop() + V_H - 16; ng.ng_Height = 12; ng.ng_GadgetID = 0;
        g = g_note = CreateGadget(TEXT_KIND, g, &ng, GTTX_Text, (ULONG)note, GTTX_Border, TRUE, TAG_DONE);
        if (!g || !open_view(&sw, sw.glist, LISTVIEWIDCMP | CYCLEIDCMP | STRINGIDCMP, 60, 20)) {
            close_view(&sw);
            g_show = g_find = g_note = NULL;
            set_status("Not enough memory for the store window");
            return;
        }
    } else {
        WindowToFront(sw.w);
        ActivateWindow(sw.w);
    }
    if (!have_front) load_front();
    else rebuild_store();
}

static void close_store_window(void)
{
    if (sw.w) GT_SetGadgetAttrs(sw.lv, sw.w, NULL, GTLV_Labels, ~0UL, TAG_DONE);
    NewList(&sw.lines); /* its nodes live in snodes */
    close_view(&sw);
    free(snodes);
    snodes = NULL;
    g_show = g_find = g_note = NULL;
}

/* ---------------- a game's page ---------------- */

static void draw_game_header(void)
{
    struct RastPort *rp;
    int x = wleft() + 8, y = wtop() + 2, tx = x + PIC_W + 8, line = 0;
    char t[128], name[2 * SIDE_CHARS + 1];
    if (!gw.w) return;
    rp = gw.w->RPort;
    SetAPen(rp, dri->dri_Pens[BACKGROUNDPEN]);
    RectFill(rp, x, y, x + V_W - 17, y + PIC_H + 1);
    if (have_pic) pics_draw(rp, x, y + 1, PIC_W, PIC_H, pic);
    SetFont(rp, scr->RastPort.Font);
    SetDrMd(rp, JAM1);
    /* the name on up to two lines, then the price, then the date */
    utf8_to_latin1(app.name, name, sizeof name);
    SetAPen(rp, dri->dri_Pens[TEXTPEN]);
    {
        const char *p = name;
        while (*p && line < 2) {
            int take = (int)strlen(p);
            if (take > SIDE_CHARS) {
                int k = SIDE_CHARS;
                while (k > SIDE_CHARS / 2 && p[k] != ' ') k--;
                take = p[k] == ' ' ? k : SIDE_CHARS;
            }
            Move(rp, tx, y + 8 + 10 * line);
            Text(rp, (STRPTR)p, (ULONG)take);
            p += take;
            while (*p == ' ') p++;
            line++;
        }
    }
    if (app.price[0]) {
        char pr[24];
        utf8_to_latin1(app.price, pr, sizeof pr);
        if (app.discount) snprintf(t, sizeof t, "%s  -%d%%", pr, app.discount);
        else snprintf(t, sizeof t, "%s", pr);
        t[SIDE_CHARS] = 0;
        SetAPen(rp, dri->dri_Pens[HIGHLIGHTTEXTPEN]);
        Move(rp, tx, y + 30);
        Text(rp, (STRPTR)t, (ULONG)strlen(t));
    }
    if (app.released[0]) {
        char d[40];
        utf8_to_latin1(app.released, d, sizeof d);
        snprintf(t, sizeof t, "%s%s", app.coming_soon ? "Due: " : "Out: ", d);
        t[SIDE_CHARS] = 0;
        SetAPen(rp, dri->dri_Pens[TEXTPEN]);
        Move(rp, tx, y + 41);
        Text(rp, (STRPTR)t, (ULONG)strlen(t));
    }
}

static void rebuild_game(void)
{
    char t[V_CHARS + 1], n[16];
    if (!gw.w) return;
    GT_SetGadgetAttrs(gw.lv, gw.w, NULL, GTLV_Labels, ~0UL, TAG_DONE);
    free_lines(&gw.lines);
    if (app.discount && app.price_before[0]) {
        snprintf(t, sizeof t, "Price:       %s, was %s", app.price, app.price_before);
        add_wrapped(&gw.lines, "", t);
    }
    if (app.developers[0]) add_wrapped(&gw.lines, "Developer:   ", app.developers);
    if (app.publishers[0]) add_wrapped(&gw.lines, "Publisher:   ", app.publishers);
    if (app.genres[0]) add_wrapped(&gw.lines, "Genres:      ", app.genres);
    if (app.platforms[0]) add_wrapped(&gw.lines, "Platforms:   ", app.platforms);
    if (app.metacritic) {
        snprintf(t, sizeof t, "Metacritic:  %d", app.metacritic);
        add_line(&gw.lines, t);
    }
    if (app.recommendations) {
        fmt_num((unsigned long)app.recommendations, n, sizeof n);
        snprintf(t, sizeof t, "Recommended by %s players", n);
        add_line(&gw.lines, t);
    }
    if (strcmp(app.type, "game") && app.type[0]) {
        char ty[16];
        utf8_to_latin1(app.type, ty, sizeof ty);
        snprintf(t, sizeof t, "Type:        %s", !strcmp(ty, "dlc") ? "DLC (needs the game)" : ty);
        add_line(&gw.lines, t);
    }
    if (app.about) {
        add_line(&gw.lines, "");
        add_paragraphs(&gw.lines, app.about);
    }
    GT_SetGadgetAttrs(gw.lv, gw.w, NULL, GTLV_Labels, (ULONG)&gw.lines, GTLV_Top, 0, TAG_DONE);
}

void store_game_open(uint32_t appid)
{
    static uint8_t rgb[PIC_W * PIC_H * 3];
    char t[120];
    int r;
    if (!appid) return;
    busy(1);
    if (sw.w) set_note("Getting the game's page...");
    store_app_free(&app);
    r = store_app(appid, &app);
    have_pic = r == 0 && store_picture(&app, PIC_W, PIC_H, rgb) == 0;
    busy(0);
    if (r != 0) {
        snprintf(t, sizeof t, r > 0 ? "That game isn't on the store here" : "Could not get the page (%s)", plat_error());
        if (sw.w) set_note(t);
        else set_status(t);
        return;
    }
    if (have_pic) pics_dither(rgb, PIC_W, PIC_H, PIC_W, PIC_H, pic);
    utf8_to_latin1(app.name, t, sizeof t);
    snprintf(gw.title, sizeof gw.title, "Store: %.60s", t);
    if (!gw.w) {
        struct NewGadget ng;
        struct Gadget *g;
        NewList(&gw.lines);
        g = CreateContext(&gw.glist);
        memset(&ng, 0, sizeof ng);
        ng.ng_TextAttr = &topaz8;
        ng.ng_VisualInfo = vi;
        ng.ng_LeftEdge = wleft() + 8; ng.ng_TopEdge = wtop() + PIC_H + 6; ng.ng_Width = V_W - 16;
        ng.ng_Height = V_H - PIC_H - 8;
        g = gw.lv = CreateGadget(LISTVIEW_KIND, g, &ng, GTLV_ReadOnly, TRUE, GTLV_Labels, (ULONG)&gw.lines, TAG_DONE);
        if (!g || !open_view(&gw, gw.glist, LISTVIEWIDCMP, 160, 36)) {
            close_view(&gw);
            set_status("Not enough memory for the game's page");
            return;
        }
    } else {
        SetWindowTitles(gw.w, (STRPTR)gw.title, (STRPTR)~0);
        WindowToFront(gw.w);
        ActivateWindow(gw.w);
    }
    draw_game_header();
    rebuild_game();
    if (sw.w) rebuild_store(); /* puts the usual note back */
}

/* ---------------- events ---------------- */

ULONG store_signals(void)
{
    return (sw.w ? 1UL << sw.w->UserPort->mp_SigBit : 0) | (gw.w ? 1UL << gw.w->UserPort->mp_SigBit : 0);
}

/* 1 = the window should close */
static int handle(view_t *v)
{
    struct IntuiMessage *im;
    int close = 0;
    while (v->w && (im = GT_GetIMsg(v->w->UserPort))) {
        ULONG cls = im->Class;
        UWORD code = im->Code;
        struct Gadget *gad = im->IAddress;
        GT_ReplyIMsg(im);
        if (cls == IDCMP_CLOSEWINDOW) close = 1;
        else if (cls == IDCMP_REFRESHWINDOW) {
            GT_BeginRefresh(v->w);
            if (v == &gw) draw_game_header();
            GT_EndRefresh(v->w, TRUE);
        } else if (cls == IDCMP_GADGETUP && v == &sw) {
            if (gad->GadgetID == SG_SHOW) {
                show = code;
                rebuild_store();
            } else if (gad->GadgetID == SG_FIND) {
                search((const char *)((struct StringInfo *)g_find->SpecialInfo)->Buffer);
            } else if (gad->GadgetID == SG_LIST && code < shown()->n) {
                store_game_open(shown()->items[code].appid);
                return 0; /* the game's page is in front now */
            }
        }
    }
    return close;
}

void store_handle(void)
{
    if (sw.w && handle(&sw)) close_store_window();
    if (gw.w && handle(&gw)) close_view(&gw);
}

void store_close_all(void)
{
    close_store_window();
    close_view(&gw);
    store_app_free(&app);
    store_list_free(&found);
    store_free(&ST);
    have_front = 0;
}
