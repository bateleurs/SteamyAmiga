/* The profile window and the games window. Each is opened from the main window for one person at a time;
 * Steam's answers arrive later through views_on_profile / views_on_library and fill them in. */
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

#include "../src/util.h"
#include "gui.h"
#include "pics.h"

#define PIC_W 64           /* the medium picture, 64x32 on a hi-res screen */
#define PIC_H 32
#define NAME_CHARS 36      /* a game's name, in the games list; its time takes the rest of the line */

static const char *const MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

/* ---------------- shared ---------------- */

int wleft(void) { return scr->WBorLeft; }
int wtop(void) { return scr->WBorTop + scr->Font->ta_YSize + 1; }

void add_line(struct List *l, const char *latin1)
{
    size_t n = strlen(latin1);
    struct Node *nd = malloc(sizeof *nd + n + 1);
    if (!nd) return;
    memset(nd, 0, sizeof *nd);
    nd->ln_Name = (char *)(nd + 1);
    memcpy(nd->ln_Name, latin1, n + 1);
    AddTail(l, nd);
}

void free_lines(struct List *l)
{
    struct Node *n;
    while ((n = RemHead(l))) free(n);
}

/* label + text (UTF-8), wrapped at spaces; later lines are indented as far as the label. */
void add_wrapped(struct List *l, const char *label, const char *utf8)
{
    char text[2048], line[V_CHARS + 1];
    const char *p = text;
    int indent = (int)strlen(label), first = 1;
    if (indent > V_CHARS / 2) indent = V_CHARS / 2;
    utf8_to_latin1(utf8, text, sizeof text);
    while (*p || first) {
        int room = V_CHARS - indent, take = (int)strlen(p);
        if (take > room) {
            int k = room;
            while (k > room / 2 && p[k] != ' ') k--;
            take = p[k] == ' ' ? k : room;
        }
        snprintf(line, sizeof line, "%-*.*s%.*s", indent, indent, first ? label : "", take, p);
        add_line(l, line);
        p += take;
        while (*p == ' ') p++;
        first = 0;
    }
}

void add_paragraphs(struct List *l, const char *utf8)
{
    /* paragraph by paragraph: the conversion to Latin-1 turns line breaks into spaces */
    char para[2048];
    while (*utf8) {
        size_t n = strcspn(utf8, "\n");
        snprintf(para, sizeof para, "%.*s", (int)n, utf8);
        add_wrapped(l, "  ", para);
        utf8 += n;
        if (*utf8) utf8++;
    }
}

/* 1234567 -> "1,234,567" */
void fmt_num(unsigned long v, char *out, size_t n)
{
    char t[16];
    int len = snprintf(t, sizeof t, "%lu", v), i, o = 0;
    for (i = 0; i < len && o + 2 < (int)n; i++) {
        if (i && (len - i) % 3 == 0) out[o++] = ',';
        out[o++] = t[i];
    }
    out[o] = 0;
}

static void fmt_date(uint32_t t, char *out, size_t n)
{
    int y, m, d;
    unix_date(t, &y, &m, &d);
    snprintf(out, n, "%d %s %d", d, MONTHS[m - 1], y);
}

static void name_of(uint64_t id, char *out, size_t n)
{
    friend_t *f = steam_friend(&S, id);
    utf8_to_latin1(f && f->name[0] ? f->name : "...", out, n);
}

struct Window *open_view(view_t *v, struct Gadget *glist, ULONG idcmp, int x, int y)
{
    /* cascaded over the main window, but never past the screen's edge */
    int ow = V_W + scr->WBorLeft + scr->WBorRight + 18, oh = V_H + wtop() + scr->WBorBottom + 2;
    if (x > scr->Width - ow) x = scr->Width - ow;
    if (y > scr->Height - oh) y = scr->Height - oh;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    v->w = OpenWindowTags(NULL, WA_Left, x, WA_Top, y, WA_Title, (ULONG)v->title, WA_InnerWidth, V_W, WA_InnerHeight, V_H,
                          WA_PubScreen, (ULONG)scr, WA_Gadgets, (ULONG)glist, WA_DragBar, TRUE,
                          WA_DepthGadget, TRUE, WA_CloseGadget, TRUE, WA_Activate, TRUE,
                          WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_REFRESHWINDOW | idcmp, TAG_DONE);
    if (!v->w) return NULL;
    GT_RefreshWindow(v->w, NULL);
    return v->w;
}

void close_view(view_t *v)
{
    if (!v->w && !v->glist) return; /* never opened: its list was never set up */
    if (v->w) CloseWindow(v->w);
    if (v->glist) FreeGadgets(v->glist);
    v->w = NULL;
    v->glist = v->lv = NULL;
    free_lines(&v->lines);
}

static void set_lines(view_t *v, int top_line)
{
    GT_SetGadgetAttrs(v->lv, v->w, NULL, GTLV_Labels, (ULONG)&v->lines, GTLV_Top, top_line, TAG_DONE);
}

static void detach_lines(view_t *v)
{
    GT_SetGadgetAttrs(v->lv, v->w, NULL, GTLV_Labels, ~0UL, TAG_DONE);
    free_lines(&v->lines);
}

/* ---------------- profile ---------------- */

enum { PG_LIST = 1, PG_GAMES };

static view_t prof;
static uint8_t prof_pic[PIC_W * PIC_H];
static char prof_pic_hash[41];
static int prof_have_pic;

static void draw_profile_header(void)
{
    struct RastPort *rp;
    friend_t *f = steam_friend(&S, S.profile.id);
    int x = wleft() + 8, y = wtop() + 2;
    char name[NAME_CHARS + 1], line[64];
    if (!prof.w) return;
    rp = prof.w->RPort;
    SetAPen(rp, dri->dri_Pens[BACKGROUNDPEN]);
    RectFill(rp, x, y, x + V_W - 17, y + PIC_H + 1);
    if (prof_have_pic) pics_draw(rp, x, y + 1, PIC_W, PIC_H, prof_pic);
    SetFont(rp, scr->RastPort.Font);
    SetDrMd(rp, JAM1);
    name_of(S.profile.id, name, sizeof name);
    SetAPen(rp, dri->dri_Pens[TEXTPEN]);
    Move(rp, x + PIC_W + 8, y + 12);
    Text(rp, (STRPTR)name, (ULONG)strlen(name));
    if (!f) return;
    if (f->game[0] && f->state != PS_OFFLINE) {
        char g[48];
        utf8_to_latin1(f->game, g, sizeof g);
        snprintf(line, sizeof line, "Playing %s", g);
    } else {
        snprintf(line, sizeof line, "%s", state_words(f));
    }
    line[(V_W - 16 - PIC_W - 8) / 8] = 0;
    SetAPen(rp, dri->dri_Pens[f->state == PS_OFFLINE ? SHADOWPEN : HIGHLIGHTTEXTPEN]);
    Move(rp, x + PIC_W + 8, y + 26);
    Text(rp, (STRPTR)line, (ULONG)strlen(line));
}

static int by_recent_minutes(const void *a, const void *b)
{
    const game_t *x = *(game_t *const *)a, *y = *(game_t *const *)b;
    return x->minutes_2weeks < y->minutes_2weeks ? 1 : x->minutes_2weeks > y->minutes_2weeks ? -1 : 0;
}

static void profile_games_lines(struct List *l)
{
    const library_t *lib = &S.library;
    char line[V_CHARS + 1], n1[16], n2[16];
    unsigned long total = 0;
    game_t **recent;
    int i, nrecent = 0;
    if (lib->id != S.profile.id) return;
    if (lib->state == 0) { add_line(l, "Games:         loading..."); return; }
    if (lib->state < 0) { add_line(l, "Games:         private"); return; }
    for (i = 0; i < lib->ngames; i++) total += lib->games[i].minutes;
    fmt_num((unsigned long)lib->ngames, n1, sizeof n1);
    fmt_num(total / 60, n2, sizeof n2);
    snprintf(line, sizeof line, "Games:         %s, %s hours played", n1, n2);
    add_line(l, line);
    recent = malloc(sizeof *recent * (size_t)(lib->ngames + 1));
    if (!recent) return;
    for (i = 0; i < lib->ngames; i++)
        if (lib->games[i].minutes_2weeks) recent[nrecent++] = &lib->games[i];
    qsort(recent, (size_t)nrecent, sizeof *recent, by_recent_minutes);
    for (i = 0; i < nrecent && i < 3; i++) {
        char g[NAME_CHARS + 1];
        utf8_to_latin1(recent[i]->name, g, sizeof g);
        g[26] = 0; /* room for the time after it */
        snprintf(line, sizeof line, "%-15s%-26s %4lu h", i ? "" : "Played lately:", g,
                 (unsigned long)((recent[i]->minutes_2weeks + 30) / 60));
        add_line(l, line);
    }
    free(recent);
}

static void rebuild_profile(void)
{
    const profile_t *p = &S.profile;
    friend_t *f = steam_friend(&S, p->id);
    char line[V_CHARS + 1], date[24];
    if (!prof.w) return;
    detach_lines(&prof);
    if (p->state == 0) {
        add_line(&prof.lines, "Asking Steam...");
    } else if (p->state < 0) {
        add_line(&prof.lines, "Steam didn't send this profile.");
        add_line(&prof.lines, "It may be private.");
    } else {
        if (p->real_name[0]) add_wrapped(&prof.lines, "Real name:     ", p->real_name);
        if (p->location[0]) add_wrapped(&prof.lines, "From:          ", p->location);
        if (p->headline[0]) add_wrapped(&prof.lines, "Headline:      ", p->headline);
        if (p->created) {
            fmt_date(p->created, date, sizeof date);
            snprintf(line, sizeof line, "Member since:  %s", date);
            add_line(&prof.lines, line);
        }
    }
    if (f && f != &S.me && f->state == PS_OFFLINE && f->last_online) {
        fmt_date(f->last_online, date, sizeof date);
        snprintf(line, sizeof line, "Last online:   %s", date);
        add_line(&prof.lines, line);
    }
    profile_games_lines(&prof.lines);
    if (p->state > 0 && p->summary[0]) {
        add_line(&prof.lines, "");
        add_line(&prof.lines, "About:");
        add_paragraphs(&prof.lines, p->summary);
    }
    set_lines(&prof, 0);
}

static void set_profile_title(void)
{
    char name[48];
    name_of(S.profile.id, name, sizeof name);
    snprintf(prof.title, sizeof prof.title, "Profile: %s", name);
    if (prof.w) SetWindowTitles(prof.w, (STRPTR)prof.title, (STRPTR)~0);
}

void views_profile_open(uint64_t id)
{
    static uint8_t rgb[AVATAR_MEDIUM * AVATAR_MEDIUM * 3];
    friend_t *f = steam_friend(&S, id);
    if (!id) return;
    steam_request_profile(&S, id);
    if (f && (!prof_have_pic || strcmp(prof_pic_hash, f->avatar))) {
        set_busy(1);
        prof_have_pic = avatar_get(&AC, f->avatar, AVATAR_MEDIUM, rgb) == 0;
        set_busy(0);
        if (prof_have_pic) {
            pics_dither(rgb, AVATAR_MEDIUM, AVATAR_MEDIUM, PIC_W, PIC_H, prof_pic);
            memcpy(prof_pic_hash, f->avatar, sizeof prof_pic_hash);
        }
    } else if (!f) {
        prof_have_pic = 0;
    }
    set_profile_title();
    if (!prof.w) {
        struct NewGadget ng;
        struct Gadget *g;
        NewList(&prof.lines);
        g = CreateContext(&prof.glist);
        memset(&ng, 0, sizeof ng);
        ng.ng_TextAttr = &topaz8;
        ng.ng_VisualInfo = vi;
        ng.ng_LeftEdge = wleft() + 8; ng.ng_TopEdge = wtop() + 38; ng.ng_Width = V_W - 16; ng.ng_Height = V_H - 58;
        ng.ng_GadgetID = PG_LIST;
        g = prof.lv = CreateGadget(LISTVIEW_KIND, g, &ng, GTLV_ReadOnly, TRUE, GTLV_Labels, (ULONG)&prof.lines, TAG_DONE);
        ng.ng_TopEdge = wtop() + V_H - 17; ng.ng_Width = 120; ng.ng_Height = 14;
        ng.ng_GadgetText = (STRPTR) "Games...";
        ng.ng_GadgetID = PG_GAMES;
        g = CreateGadget(BUTTON_KIND, g, &ng, TAG_DONE);
        if (!g || !open_view(&prof, prof.glist, LISTVIEWIDCMP | BUTTONIDCMP, 40, 14)) {
            close_view(&prof);
            set_status("Not enough memory for the profile window");
            return;
        }
    } else {
        WindowToFront(prof.w);
        ActivateWindow(prof.w);
    }
    draw_profile_header();
    rebuild_profile();
}

/* ---------------- games ---------------- */

enum { LG_SORT = 1, LG_FIND, LG_LIST };
enum { SORT_PLAYED, SORT_NAME, SORT_RECENT };

typedef struct {
    struct Node node;
    uint32_t appid;
    char text[V_CHARS + 1];
} lnode_t;

static view_t lib;
static struct Gadget *g_sort, *g_find, *g_total;
static lnode_t *lib_nodes;
static int sort_mode;
static char total_text[80];
static STRPTR sort_labels[] = {(STRPTR) "Most played", (STRPTR) "Name", (STRPTR) "Recently played", NULL};

static int low1(int c) /* Latin-1 lower case */
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7)) return c + 32;
    return c;
}

static int name_cmp(const char *a, const char *b)
{
    while (*a && low1((unsigned char)*a) == low1((unsigned char)*b)) a++, b++;
    return low1((unsigned char)*a) - low1((unsigned char)*b);
}

static int cmp_games(const void *pa, const void *pb)
{
    const game_t *a = *(game_t *const *)pa, *b = *(game_t *const *)pb;
    if (sort_mode == SORT_PLAYED && a->minutes != b->minutes) return a->minutes < b->minutes ? 1 : -1;
    if (sort_mode == SORT_RECENT && a->last_played != b->last_played) return a->last_played < b->last_played ? 1 : -1;
    return name_cmp(a->name, b->name); /* UTF-8, but good enough for an order */
}

static int contains(const char *hay, const char *needle)
{
    size_t i, n = strlen(needle);
    if (!n) return 1;
    for (; *hay; hay++) {
        for (i = 0; i < n && hay[i] && low1((unsigned char)hay[i]) == low1((unsigned char)needle[i]); i++) {}
        if (i == n) return 1;
    }
    return 0;
}

static void game_time(const game_t *g, char *out, size_t n)
{
    char num[16];
    if (!g->minutes) snprintf(out, n, "-");
    else if (g->minutes < 60) snprintf(out, n, "%lu min", (unsigned long)g->minutes);
    else {
        fmt_num((unsigned long)((g->minutes + 30) / 60), num, sizeof num);
        snprintf(out, n, "%s h", num);
    }
}

static void rebuild_library(void)
{
    const library_t *l = &S.library;
    const char *find = g_find ? (const char *)((struct StringInfo *)g_find->SpecialInfo)->Buffer : "";
    char name[48];
    game_t **order;
    int i, shown = 0;
    unsigned long total = 0;
    if (!lib.w) return;
    GT_SetGadgetAttrs(lib.lv, lib.w, NULL, GTLV_Labels, ~0UL, TAG_DONE);
    NewList(&lib.lines);
    free(lib_nodes);
    lib_nodes = NULL;
    name_of(l->id, name, sizeof name);
    snprintf(lib.title, sizeof lib.title, "Games: %s", name);
    SetWindowTitles(lib.w, (STRPTR)lib.title, (STRPTR)~0);
    if (l->state == 0) snprintf(total_text, sizeof total_text, "Asking Steam...");
    else if (l->state < 0) snprintf(total_text, sizeof total_text, "Steam didn't send the list: it may be private");
    else if (!l->ngames) snprintf(total_text, sizeof total_text, "No games, or they are private");
    if (l->state > 0 && l->ngames) {
        /* (click a game to see its store page) */
        order = malloc(sizeof *order * (size_t)l->ngames);
        lib_nodes = calloc((size_t)l->ngames, sizeof *lib_nodes);
        if (!order || !lib_nodes) {
            free(order);
            free(lib_nodes);
            lib_nodes = NULL;
            snprintf(total_text, sizeof total_text, "Not enough memory for the list");
        } else {
            char n1[16], n2[16];
            for (i = 0; i < l->ngames; i++) order[i] = &l->games[i];
            qsort(order, (size_t)l->ngames, sizeof *order, cmp_games);
            for (i = 0; i < l->ngames; i++) {
                lnode_t *nd = &lib_nodes[shown];
                char g[64], t[16];
                total += order[i]->minutes;
                utf8_to_latin1(order[i]->name, g, sizeof g);
                if (!contains(g, find)) continue;
                g[NAME_CHARS] = 0;
                game_time(order[i], t, sizeof t);
                snprintf(nd->text, sizeof nd->text, "%-*s %*s", NAME_CHARS, g, V_CHARS - NAME_CHARS - 1, t);
                nd->node.ln_Name = nd->text;
                nd->appid = order[i]->appid;
                AddTail(&lib.lines, &nd->node);
                shown++;
            }
            free(order);
            fmt_num((unsigned long)l->ngames, n1, sizeof n1);
            fmt_num(total / 60, n2, sizeof n2);
            if (find[0]) snprintf(total_text, sizeof total_text, "%d of %s games found", shown, n1);
            else snprintf(total_text, sizeof total_text, "%s games, %s hours played%s", n1, n2,
                          l->ngames >= STEAM_MAX_GAMES ? " (list cut short)" : "");
        }
    }
    GT_SetGadgetAttrs(lib.lv, lib.w, NULL, GTLV_Labels, (ULONG)&lib.lines, GTLV_Top, 0, TAG_DONE);
    GT_SetGadgetAttrs(g_total, lib.w, NULL, GTTX_Text, (ULONG)total_text, TAG_DONE);
}

void views_library_open(uint64_t id)
{
    if (!id) return;
    if (S.library.id != id || S.library.state < 0) steam_request_library(&S, id);
    if (!lib.w) {
        struct NewGadget ng;
        struct Gadget *g;
        NewList(&lib.lines);
        snprintf(lib.title, sizeof lib.title, "Games");
        g = CreateContext(&lib.glist);
        memset(&ng, 0, sizeof ng);
        ng.ng_TextAttr = &topaz8;
        ng.ng_VisualInfo = vi;
        ng.ng_LeftEdge = wleft() + 48; ng.ng_TopEdge = wtop() + 2; ng.ng_Width = 160; ng.ng_Height = 14;
        ng.ng_GadgetText = (STRPTR) "Sort";
        ng.ng_Flags = PLACETEXT_LEFT;
        ng.ng_GadgetID = LG_SORT;
        g = g_sort = CreateGadget(CYCLE_KIND, g, &ng, GTCY_Labels, (ULONG)sort_labels, GTCY_Active, sort_mode, TAG_DONE);
        ng.ng_LeftEdge = wleft() + 260; ng.ng_Width = V_W - 268;
        ng.ng_GadgetText = (STRPTR) "Find";
        ng.ng_GadgetID = LG_FIND;
        g = g_find = CreateGadget(STRING_KIND, g, &ng, GTST_MaxChars, 40, TAG_DONE);
        ng.ng_LeftEdge = wleft() + 8; ng.ng_TopEdge = wtop() + 20; ng.ng_Width = V_W - 16; ng.ng_Height = V_H - 40;
        ng.ng_GadgetText = NULL;
        ng.ng_Flags = 0;
        ng.ng_GadgetID = LG_LIST;
        g = lib.lv = CreateGadget(LISTVIEW_KIND, g, &ng, GTLV_Labels, (ULONG)&lib.lines, TAG_DONE); /* click: store page */
        ng.ng_TopEdge = wtop() + V_H - 16; ng.ng_Height = 12; ng.ng_GadgetID = 0;
        g = g_total = CreateGadget(TEXT_KIND, g, &ng, GTTX_Text, (ULONG)total_text, GTTX_Border, TRUE, TAG_DONE);
        if (!g || !open_view(&lib, lib.glist, LISTVIEWIDCMP | CYCLEIDCMP | STRINGIDCMP, 200, 30)) {
            close_view(&lib);
            g_sort = g_find = g_total = NULL;
            set_status("Not enough memory for the games window");
            return;
        }
    } else {
        WindowToFront(lib.w);
        ActivateWindow(lib.w);
    }
    rebuild_library();
}

static void close_library(void)
{
    if (lib.w) GT_SetGadgetAttrs(lib.lv, lib.w, NULL, GTLV_Labels, ~0UL, TAG_DONE);
    NewList(&lib.lines); /* its nodes live in lib_nodes, not one malloc each */
    close_view(&lib);
    free(lib_nodes);
    lib_nodes = NULL;
    g_sort = g_find = g_total = NULL;
}

/* ---------------- from Steam, and from the user ---------------- */

void views_on_profile(const profile_t *p)
{
    set_profile_title();
    rebuild_profile();
}

void views_on_library(const library_t *l)
{
    rebuild_library();
    if (prof.w && l->id == S.profile.id) rebuild_profile();
}

void views_friends_changed(void)
{
    /* a name or status may have arrived; the profile shows "last online" too */
    if (prof.w) {
        set_profile_title();
        draw_profile_header();
    }
}

ULONG views_signals(void)
{
    return (prof.w ? 1UL << prof.w->UserPort->mp_SigBit : 0) | (lib.w ? 1UL << lib.w->UserPort->mp_SigBit : 0);
}

/* 1 = the window should close */
static int handle_view(view_t *v)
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
            if (v == &prof) draw_profile_header();
            GT_EndRefresh(v->w, TRUE);
        } else if (cls == IDCMP_GADGETUP) {
            if (v == &prof && gad->GadgetID == PG_GAMES) {
                views_library_open(S.profile.id);
                return 0; /* the games window is in front now; prof's other messages wait for the next turn */
            }
            if (v == &lib && gad->GadgetID == LG_SORT) {
                sort_mode = code;
                rebuild_library();
            } else if (v == &lib && gad->GadgetID == LG_FIND) {
                rebuild_library();
            } else if (v == &lib && gad->GadgetID == LG_LIST) {
                struct Node *n;
                int i = 0;
                for (n = lib.lines.lh_Head; n->ln_Succ && i < code; n = n->ln_Succ) i++;
                if (n->ln_Succ) {
                    store_game_open(((lnode_t *)n)->appid);
                    return 0; /* the game's page is in front now */
                }
            }
        }
    }
    return close;
}

void views_handle(void)
{
    if (prof.w && handle_view(&prof)) close_view(&prof);
    if (lib.w && handle_view(&lib)) close_library();
}

#if defined(VIEWS_DEMO) && VIEWS_DEMO == 2
/* Test builds: what picking "Name" and typing in Find would do, for an emulator that can't take clicks. */
void views_demo_find(const char *text, int mode)
{
    if (!lib.w) return;
    sort_mode = mode;
    GT_SetGadgetAttrs(g_sort, lib.w, NULL, GTCY_Active, mode, TAG_DONE);
    GT_SetGadgetAttrs(g_find, lib.w, NULL, GTST_String, (ULONG)text, TAG_DONE);
    rebuild_library();
}
#endif

void views_close_all(void)
{
    close_view(&prof);
    close_library();
}
