/* SteamyAmiga's window: friends with their pictures on the left, the chat on the right with the friend's
 * picture above it, a line to type in. Sign-in is by QR code only. Profiles and games are in views.c.
 * AmigaOS 3.0+ (GadTools, Intuition V39). Text is shown in ISO-8859-1. */
#include <exec/types.h>
#include <exec/memory.h>
#include <intuition/intuition.h>
#include <libraries/gadtools.h>
#include <utility/hooks.h>
#include <graphics/gfxbase.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/gadtools.h>
#include <proto/graphics.h>
#include <clib/alib_protos.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/avatar.h"
#include "../src/platform.h"
#include "../src/steam.h"
#include "../src/util.h"
#include "../third_party/qrcodegen/qrcodegen.h"
#include "gui.h"
#include "pics.h"
#include "plat_amiga.h"

/* 4 KB of stack is not enough for AmiSSL's handshake. */
unsigned long __stack = 65536;

struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
struct Library *GadToolsBase;

static const char VERSION[] = "$VER: SteamyAmiga 0.1 (11.12.2026)";

struct TextAttr topaz8 = {(STRPTR) "topaz.font", 8, 0, 0};

/* ---------------- layout (inside the window) ---------------- */

#define W_INNER 620
#define H_INNER 224
#define LIST_X 8
#define LIST_W 200
#define ROW_H 18           /* a 32x16 picture (square on a hi-res screen) and a line of text */
#define PIC_W 32
#define PIC_H 16
#define CHAT_X 216
#define CHAT_W 396
#define HEAD_Y 2
#define HEAD_PIC_W 64      /* the medium picture, 64x32 on screen */
#define HEAD_PIC_H 32
#define HEAD_BTN_W 76     /* the Profile and Games buttons, at the right of the header */
#define CHAT_Y 38
#define LINE_CHARS 45      /* what fits in the chat listview at 8 pixels a letter */
#define MAX_LINES 200

/* ---------------- state ---------------- */

steam_t S;
avatar_conn_t AC;
struct Screen *scr;
struct DrawInfo *dri;
APTR vi;
static struct Window *win;
static struct Gadget *glist, *g_friends, *g_chat, *g_input, *g_status, *g_profile, *g_games;
static struct Menu *menus;
static struct Window *qrwin;
static int left, top;

typedef struct {
    char hash[41];                 /* the picture this is, "" = not fetched yet */
    int failed;
    uint8_t small[PIC_W * PIC_H];  /* pen numbers */
} pic_t;

typedef struct {
    struct Node node;
    uint64_t id;
    pic_t *pic;
    char text[72];
} fnode_t;

static struct List friend_list;
static fnode_t *fnodes;
static int friend_count;
static uint64_t chat_with;
static uint8_t head_pic[HEAD_PIC_W * HEAD_PIC_H];
static char head_hash[41];
static int head_have;

typedef struct chatlog {
    struct chatlog *next;
    uint64_t id;
    struct List lines;
    int nlines;
} chatlog_t;
static chatlog_t *logs;

static char status_text[128] = "Starting...";
static char pending_qr[512];
static int want_qr, signed_in, login_failed, quit, list_dirty;

enum { M_QR = 1, M_SIGNOUT, M_ABOUT, M_QUIT, M_ONLINE, M_AWAY, M_BUSY, M_INVISIBLE, M_MY_PROFILE, M_MY_GAMES,
       M_FRIEND_PROFILE, M_FRIEND_GAMES, M_STORE };
enum { G_FRIENDS = 1, G_CHAT, G_INPUT, G_PROFILE, G_GAMES };

static struct NewMenu newmenu[] = {
    {NM_TITLE, (STRPTR) "Project", 0, 0, 0, 0},
    {NM_ITEM, (STRPTR) "Sign in with QR code...", (STRPTR) "Q", 0, 0, (APTR)M_QR},
    {NM_ITEM, (STRPTR) "Sign out and forget", 0, 0, 0, (APTR)M_SIGNOUT},
    {NM_ITEM, NM_BARLABEL, 0, 0, 0, 0},
    {NM_ITEM, (STRPTR) "About...", 0, 0, 0, (APTR)M_ABOUT},
    {NM_ITEM, (STRPTR) "Quit", (STRPTR) "X", 0, 0, (APTR)M_QUIT},
    {NM_TITLE, (STRPTR) "Status", 0, 0, 0, 0},
    {NM_ITEM, (STRPTR) "Online", 0, 0, 0, (APTR)M_ONLINE},
    {NM_ITEM, (STRPTR) "Away", 0, 0, 0, (APTR)M_AWAY},
    {NM_ITEM, (STRPTR) "Busy", 0, 0, 0, (APTR)M_BUSY},
    {NM_ITEM, (STRPTR) "Invisible", 0, 0, 0, (APTR)M_INVISIBLE},
    {NM_TITLE, (STRPTR) "Profiles", 0, 0, 0, 0},
    {NM_ITEM, (STRPTR) "My profile...", 0, 0, 0, (APTR)M_MY_PROFILE},
    {NM_ITEM, (STRPTR) "My games...", 0, 0, 0, (APTR)M_MY_GAMES},
    {NM_ITEM, NM_BARLABEL, 0, 0, 0, 0},
    {NM_ITEM, (STRPTR) "Friend's profile...", (STRPTR) "P", 0, 0, (APTR)M_FRIEND_PROFILE},
    {NM_ITEM, (STRPTR) "Friend's games...", (STRPTR) "G", 0, 0, (APTR)M_FRIEND_GAMES},
    {NM_TITLE, (STRPTR) "Store", 0, 0, 0, 0},
    {NM_ITEM, (STRPTR) "Browse the store...", (STRPTR) "S", 0, 0, (APTR)M_STORE},
    {NM_END, 0, 0, 0, 0, 0},
};

/* ---------------- small helpers ---------------- */

static struct Node *new_node(const char *text)
{
    size_t n = strlen(text);
    struct Node *nd = malloc(sizeof *nd + n + 1);
    if (!nd) return NULL;
    memset(nd, 0, sizeof *nd);
    nd->ln_Name = (char *)(nd + 1);
    memcpy(nd->ln_Name, text, n + 1);
    return nd;
}

static void free_list(struct List *l)
{
    struct Node *n;
    while ((n = RemHead(l))) free(n);
}

void set_status(const char *t)
{
    snprintf(status_text, sizeof status_text, "%s", t);
    if (win) GT_SetGadgetAttrs(g_status, win, NULL, GTTX_Text, (ULONG)status_text, TAG_DONE);
}

void set_busy(int on)
{
    if (win) SetWindowPointer(win, WA_BusyPointer, on, TAG_DONE);
}

const char *state_words(const friend_t *f)
{
    static const char *n[] = {"Offline", "Online", "Busy", "Away", "Snooze", "Looking to trade",
                              "Looking to play", "Invisible"};
    return f->state >= 0 && f->state < 8 ? n[f->state] : "";
}

/* ---------------- the picture of the friend you are talking to, and their name ---------------- */

static void draw_header(void)
{
    struct RastPort *rp;
    friend_t *f;
    int x = left + CHAT_X, y = top + HEAD_Y;
    char line[80], nm[64];
    if (!win) return;
    rp = win->RPort;
    SetAPen(rp, dri->dri_Pens[BACKGROUNDPEN]);
    RectFill(rp, x, y, x + CHAT_W - HEAD_BTN_W - 5, y + HEAD_PIC_H + 1);
    f = chat_with ? steam_friend(&S, chat_with) : NULL;
    SetFont(rp, scr->RastPort.Font);
    SetDrMd(rp, JAM1);
    if (!f) {
        SetAPen(rp, dri->dri_Pens[TEXTPEN]);
        Move(rp, x, y + 20);
        Text(rp, (STRPTR) "Pick a friend to chat", 21);
        return;
    }
    if (head_have) pics_draw(rp, x, y + 1, HEAD_PIC_W, HEAD_PIC_H, head_pic);
    utf8_to_latin1(f->name, nm, sizeof nm);
    nm[(CHAT_W - HEAD_BTN_W - HEAD_PIC_W - 16) / 8] = 0;
    SetAPen(rp, dri->dri_Pens[TEXTPEN]);
    Move(rp, x + HEAD_PIC_W + 8, y + 12);
    Text(rp, (STRPTR)nm, (ULONG)strlen(nm));
    if (f->game[0] && f->state != PS_OFFLINE) {
        char g[64];
        utf8_to_latin1(f->game, g, sizeof g);
        snprintf(line, sizeof line, "Playing %s", g);
    } else {
        snprintf(line, sizeof line, "%s", state_words(f));
    }
    line[(CHAT_W - HEAD_BTN_W - HEAD_PIC_W - 16) / 8] = 0;
    SetAPen(rp, dri->dri_Pens[f->state == PS_OFFLINE ? SHADOWPEN : HIGHLIGHTTEXTPEN]);
    Move(rp, x + HEAD_PIC_W + 8, y + 26);
    Text(rp, (STRPTR)line, (ULONG)strlen(line));
}

static void load_head_pic(void)
{
    static uint8_t rgb[AVATAR_MEDIUM * AVATAR_MEDIUM * 3];
    friend_t *f = chat_with ? steam_friend(&S, chat_with) : NULL;
    if (!f) { head_have = 0; return; }
    if (head_have && !strcmp(head_hash, f->avatar)) return;
    set_busy(1);
    head_have = avatar_get(&AC, f->avatar, AVATAR_MEDIUM, rgb) == 0;
    set_busy(0);
    if (head_have) {
        pics_dither(rgb, AVATAR_MEDIUM, AVATAR_MEDIUM, HEAD_PIC_W, HEAD_PIC_H, head_pic);
        memcpy(head_hash, f->avatar, sizeof head_hash);
    }
}

/* ---------------- chat logs ---------------- */

static chatlog_t *log_for(uint64_t id)
{
    chatlog_t *l;
    for (l = logs; l; l = l->next)
        if (l->id == id) return l;
    l = calloc(1, sizeof *l);
    if (!l) return NULL;
    l->id = id;
    NewList(&l->lines);
    l->next = logs;
    logs = l;
    return l;
}

/* Adds "who: text" to a log, wrapped at word boundaries. */
static void log_add(uint64_t id, const char *who, const char *utf8)
{
    chatlog_t *l = log_for(id);
    char text[1024], line[LINE_CHARS + 1];
    const char *p;
    int first = 1, showing = win && id == chat_with;
    if (!l) return;
    utf8_to_latin1(utf8, text, sizeof text);
    if (showing) GT_SetGadgetAttrs(g_chat, win, NULL, GTLV_Labels, ~0UL, TAG_DONE);
    p = text;
    while (*p || first) {
        int room, take, prefix;
        struct Node *nd;
        if (first) prefix = snprintf(line, sizeof line, "%s: ", who);
        else prefix = snprintf(line, sizeof line, "  ");
        if (prefix > LINE_CHARS - 8) prefix = LINE_CHARS - 8;
        room = LINE_CHARS - prefix;
        take = (int)strlen(p);
        if (take > room) {
            int k = room;
            while (k > room / 2 && p[k] != ' ') k--;
            take = p[k] == ' ' ? k : room;
        }
        memcpy(line + prefix, p, (size_t)take);
        line[prefix + take] = 0;
        p += take;
        while (*p == ' ') p++;
        first = 0;
        nd = new_node(line);
        if (nd) {
            AddTail(&l->lines, nd);
            if (++l->nlines > MAX_LINES) {
                free(RemHead(&l->lines));
                l->nlines--;
            }
        }
    }
    if (showing)
        GT_SetGadgetAttrs(g_chat, win, NULL, GTLV_Labels, (ULONG)&l->lines, GTLV_MakeVisible, l->nlines - 1, TAG_DONE);
}

static void enable_header_buttons(int on)
{
    if (!win) return;
    GT_SetGadgetAttrs(g_profile, win, NULL, GA_Disabled, !on, TAG_DONE);
    GT_SetGadgetAttrs(g_games, win, NULL, GA_Disabled, !on, TAG_DONE);
}

static void show_chat(uint64_t id)
{
    chatlog_t *l = log_for(id);
    friend_t *f = steam_friend(&S, id);
    chat_with = id;
    enable_header_buttons(1);
    if (f) f->unread = 0;
    load_head_pic();
    draw_header();
    if (l)
        GT_SetGadgetAttrs(g_chat, win, NULL, GTLV_Labels, (ULONG)&l->lines, GTLV_MakeVisible,
                          l->nlines ? l->nlines - 1 : 0, TAG_DONE);
    ActivateGadget(g_input, win, NULL);
}

/* ---------------- friends list ---------------- */

static int rank(const friend_t *f)
{
    if (f->unread) return 0;
    if (f->state != PS_OFFLINE && f->appid) return 1;
    if (f->state == PS_ONLINE || f->state == PS_PLAY) return 2;
    if (f->state != PS_OFFLINE) return 3;
    return 4;
}

static int cmp_friends(const void *a, const void *b)
{
    const friend_t *x = *(friend_t *const *)a, *y = *(friend_t *const *)b;
    int r = rank(x) - rank(y);
    return r ? r : strcmp(x->name, y->name);
}

/* Draws one row: picture, name, and what they are doing (GadTools calls this, V39+). */
static ULONG draw_row(register struct Hook *h __asm("a0"), register struct Node *node __asm("a2"),
                      register struct LVDrawMsg *m __asm("a1"))
{
    fnode_t *fn = (fnode_t *)node;
    struct RastPort *rp = m->lvdm_RastPort;
    struct Rectangle *b = &m->lvdm_Bounds;
    UWORD *pn = m->lvdm_DrawInfo->dri_Pens;
    int sel = m->lvdm_State == LVR_SELECTED, tx = b->MinX + PIC_W + 4, maxc;
    friend_t *f = steam_friend(&S, fn->id);
    if (m->lvdm_MethodID != LV_DRAW) return LVCB_UNKNOWN;
    SetAPen(rp, pn[sel ? FILLPEN : BACKGROUNDPEN]);
    RectFill(rp, b->MinX, b->MinY, b->MaxX, b->MaxY);
    if (fn->pic && fn->pic->hash[0]) pics_draw(rp, b->MinX + 1, b->MinY + 1, PIC_W, PIC_H, fn->pic->small);
    SetDrMd(rp, JAM1);
    maxc = (b->MaxX - tx) / rp->TxWidth;
    if (maxc > 0) {
        int n = (int)strlen(fn->text);
        SetAPen(rp, pn[sel ? FILLTEXTPEN : TEXTPEN]);
        Move(rp, tx, b->MinY + 1 + rp->TxBaseline);
        Text(rp, (STRPTR)fn->text, (ULONG)(n < maxc ? n : maxc));
        if (f) {
            char small[48], g[48];
            if (f->unread) snprintf(small, sizeof small, "%d new", f->unread);
            else if (f->game[0] && f->state != PS_OFFLINE) {
                utf8_to_latin1(f->game, g, sizeof g);
                snprintf(small, sizeof small, "%s", g);
            } else snprintf(small, sizeof small, "%s", state_words(f));
            n = (int)strlen(small);
            SetAPen(rp, pn[sel ? FILLTEXTPEN : f->unread || (f->game[0] && f->state) ? HIGHLIGHTTEXTPEN :
                                                f->state == PS_OFFLINE ? SHADOWPEN : TEXTPEN]);
            Move(rp, tx, b->MinY + 9 + rp->TxBaseline);
            Text(rp, (STRPTR)small, (ULONG)(n < maxc ? n : maxc));
        }
    }
    return LVCB_OK;
}

static struct Hook row_hook;

static void refresh_friends(void)
{
    friend_t **sorted;
    int i, n = 0;
    if (!win) return;
    GT_SetGadgetAttrs(g_friends, win, NULL, GTLV_Labels, ~0UL, TAG_DONE);
    NewList(&friend_list);
    free(fnodes);
    fnodes = NULL;
    friend_count = 0;
    sorted = malloc(sizeof(friend_t *) * (size_t)(S.nfriends + 1));
    if (sorted) {
        for (i = 0; i < S.nfriends; i++)
            if (S.friends[i].relationship == 3) sorted[n++] = &S.friends[i];
        qsort(sorted, (size_t)n, sizeof *sorted, cmp_friends);
        fnodes = calloc((size_t)(n + 1), sizeof *fnodes);
        for (i = 0; i < n && fnodes; i++) {
            friend_t *f = sorted[i];
            fnode_t *fn = &fnodes[i];
            if (!f->ui) f->ui = calloc(1, sizeof(pic_t));
            fn->id = f->id;
            fn->pic = f->ui;
            utf8_to_latin1(f->name[0] ? f->name : "...", fn->text, sizeof fn->text);
            fn->node.ln_Name = fn->text;
            AddTail(&friend_list, &fn->node);
            friend_count++;
        }
        free(sorted);
    }
    GT_SetGadgetAttrs(g_friends, win, NULL, GTLV_Labels, (ULONG)&friend_list, TAG_DONE);
    list_dirty = 0;
}

/* Fetches one missing picture, in the order the list shows them. 1 if it did some work. */
static int fetch_one_picture(void)
{
    static uint8_t rgb[AVATAR_SMALL * AVATAR_SMALL * 3];
    int i;
    for (i = 0; i < friend_count; i++) {
        friend_t *f = steam_friend(&S, fnodes[i].id);
        pic_t *p = fnodes[i].pic;
        if (!f || !p || !f->avatar[0] || p->failed || !strcmp(p->hash, f->avatar)) continue;
        if (!AC.c) set_status("Loading pictures...");
        set_busy(1);
        if (avatar_get(&AC, f->avatar, AVATAR_SMALL, rgb) == 0) {
            pics_dither(rgb, AVATAR_SMALL, AVATAR_SMALL, PIC_W, PIC_H, p->small);
            memcpy(p->hash, f->avatar, sizeof p->hash);
        } else {
            p->failed = 1;
        }
        set_busy(0);
        list_dirty = 1;
        return 1;
    }
    if (list_dirty) {
        refresh_friends();
        set_status("Signed in. Pick a friend to chat.");
    }
    return 0;
}

/* ---------------- Steam callbacks (no windows opened in here) ---------------- */

static void cb_status(void *u, const char *t) { set_status(t); }

static void cb_qr(void *u, const char *url)
{
    snprintf(pending_qr, sizeof pending_qr, "%s", url);
    want_qr = 1;
}

static void cb_logged_on(void *u, int e)
{
    if (e == 1) {
        signed_in = 1;
        if (qrwin) {
            CloseWindow(qrwin);
            qrwin = NULL;
        }
        set_status("Signed in. Pick a friend to chat.");
    } else {
        login_failed = 1;
    }
}

static void cb_friends(void *u)
{
    refresh_friends();
    if (chat_with) draw_header();
    views_friends_changed();
}

static void cb_library(void *u, const library_t *l) { views_on_library(l); }
static void cb_profile(void *u, const profile_t *p) { views_on_profile(p); }

static void cb_message(void *u, uint64_t from, const char *text, int echo)
{
    friend_t *f = steam_friend(&S, from);
    char who[64];
    if (echo) snprintf(who, sizeof who, "You");
    else utf8_to_latin1(f && f->name[0] ? f->name : "?", who, sizeof who);
    log_add(from, who, text);
    if (from == chat_with && f) f->unread = 0;
    else DisplayBeep(scr);
    refresh_friends();
}

static void cb_typing(void *u, uint64_t from) {}

static void cb_disconnected(void *u, const char *why)
{
    signed_in = 0;
    set_status(why);
}

/* ---------------- QR window ---------------- */

static void show_qr(const char *url)
{
    static uint8_t q[qrcodegen_BUFFER_LEN_MAX], tmp[qrcodegen_BUFFER_LEN_MAX];
    /* hi-res pixels are about twice as tall as wide: 6x3 pixels make a square on the monitor */
    int size, x, y, mx = 6, my = 3, border = 4, pw, ph;
    struct RastPort *rp;
    if (!qrcodegen_encodeText(url, tmp, q, qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                              qrcodegen_Mask_AUTO, 1))
        return;
    size = qrcodegen_getSize(q);
    pw = (size + 2 * border) * mx;
    ph = (size + 2 * border) * my;
    if (qrwin && (qrwin->Width - qrwin->BorderLeft - qrwin->BorderRight < pw ||
                  qrwin->Height - qrwin->BorderTop - qrwin->BorderBottom < ph)) {
        CloseWindow(qrwin); /* a new code that needs more room */
        qrwin = NULL;
    }
    if (!qrwin) {
        qrwin = OpenWindowTags(NULL, WA_Title, (ULONG) "Scan with the Steam app", WA_InnerWidth, pw,
                               WA_InnerHeight, ph, WA_PubScreen, (ULONG)scr, WA_DragBar, TRUE,
                               WA_DepthGadget, TRUE, WA_CloseGadget, TRUE, WA_Activate, FALSE,
                               WA_IDCMP, IDCMP_CLOSEWINDOW, TAG_DONE);
        if (!qrwin) return;
    }
    rp = qrwin->RPort;
    SetAPen(rp, dri->dri_Pens[SHINEPEN]);
    RectFill(rp, qrwin->BorderLeft, qrwin->BorderTop, qrwin->Width - qrwin->BorderRight - 1,
             qrwin->Height - qrwin->BorderBottom - 1);
    SetAPen(rp, dri->dri_Pens[SHADOWPEN]);
    for (y = 0; y < size; y++)
        for (x = 0; x < size; x++)
            if (qrcodegen_getModule(q, x, y)) {
                int ox = qrwin->BorderLeft + (x + border) * mx, oy = qrwin->BorderTop + (y + border) * my;
                RectFill(rp, ox, oy, ox + mx - 1, oy + my - 1);
            }
}

/* ---------------- sign-in ---------------- */

static int ensure_connected(void)
{
    int r;
    if (S.connected) return 0;
    set_busy(1);
    r = steam_connect(&S);
    set_busy(0);
    return r;
}

static void sign_in_qr(void)
{
    if (ensure_connected() < 0) return;
    steam_login_qr(&S);
}

/* ---------------- window ---------------- */

static int open_main(void)
{
    struct NewGadget ng;
    struct Gadget *g;

    if (!(scr = LockPubScreen(NULL))) return -1;
    if (!(vi = GetVisualInfo(scr, TAG_DONE))) return -1;
    if (!(dri = GetScreenDrawInfo(scr))) return -1;
    top = scr->WBorTop + scr->Font->ta_YSize + 1;
    left = scr->WBorLeft;
    NewList(&friend_list);
    row_hook.h_Entry = (void *)draw_row;
    pics_init(scr);

    g = CreateContext(&glist);
    memset(&ng, 0, sizeof ng);
    ng.ng_TextAttr = &topaz8;
    ng.ng_VisualInfo = vi;

    ng.ng_LeftEdge = left + LIST_X; ng.ng_TopEdge = top + 2; ng.ng_Width = LIST_W; ng.ng_Height = 12;
    g = CreateGadget(TEXT_KIND, g, &ng, GTTX_Text, (ULONG) "Friends", TAG_DONE);

    ng.ng_TopEdge = top + 16; ng.ng_Height = H_INNER - 38;
    ng.ng_GadgetID = G_FRIENDS;
    g = g_friends = CreateGadget(LISTVIEW_KIND, g, &ng, GTLV_Labels, (ULONG)&friend_list, GTLV_ShowSelected, 0,
                                 GTLV_CallBack, (ULONG)&row_hook, GTLV_ItemHeight, ROW_H, TAG_DONE);

    ng.ng_LeftEdge = left + CHAT_X + CHAT_W - HEAD_BTN_W; ng.ng_TopEdge = top + HEAD_Y; ng.ng_Width = HEAD_BTN_W;
    ng.ng_Height = 14; ng.ng_GadgetText = (STRPTR) "Profile"; ng.ng_GadgetID = G_PROFILE;
    g = g_profile = CreateGadget(BUTTON_KIND, g, &ng, GA_Disabled, TRUE, TAG_DONE);
    ng.ng_TopEdge = top + HEAD_Y + 18; ng.ng_GadgetText = (STRPTR) "Games"; ng.ng_GadgetID = G_GAMES;
    g = g_games = CreateGadget(BUTTON_KIND, g, &ng, GA_Disabled, TRUE, TAG_DONE);
    ng.ng_GadgetText = NULL;

    ng.ng_LeftEdge = left + CHAT_X; ng.ng_TopEdge = top + CHAT_Y; ng.ng_Width = CHAT_W;
    ng.ng_Height = H_INNER - CHAT_Y - 38;
    ng.ng_GadgetID = G_CHAT;
    g = g_chat = CreateGadget(LISTVIEW_KIND, g, &ng, GTLV_ReadOnly, TRUE, TAG_DONE);

    ng.ng_TopEdge = top + H_INNER - 36; ng.ng_Height = 14;
    ng.ng_GadgetID = G_INPUT;
    g = g_input = CreateGadget(STRING_KIND, g, &ng, GTST_MaxChars, 500, TAG_DONE);

    ng.ng_LeftEdge = left + LIST_X; ng.ng_TopEdge = top + H_INNER - 16; ng.ng_Width = W_INNER - 16;
    ng.ng_Height = 12; ng.ng_GadgetID = 0;
    g = g_status = CreateGadget(TEXT_KIND, g, &ng, GTTX_Text, (ULONG)status_text, GTTX_Border, TRUE, TAG_DONE);
    if (!g) return -1;

    menus = CreateMenus(newmenu, TAG_DONE);
    if (!menus || !LayoutMenus(menus, vi, GTMN_NewLookMenus, TRUE, TAG_DONE)) return -1;

    win = OpenWindowTags(NULL, WA_Title, (ULONG) "SteamyAmiga", WA_InnerWidth, W_INNER, WA_InnerHeight, H_INNER,
                         WA_PubScreen, (ULONG)scr, WA_Gadgets, (ULONG)glist, WA_DragBar, TRUE, WA_DepthGadget, TRUE,
                         WA_CloseGadget, TRUE, WA_Activate, TRUE, WA_NewLookMenus, TRUE,
                         WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_MENUPICK | IDCMP_REFRESHWINDOW | LISTVIEWIDCMP |
                                       STRINGIDCMP | BUTTONIDCMP, TAG_DONE);
    if (!win) return -1;
    SetMenuStrip(win, menus);
    GT_RefreshWindow(win, NULL);
    draw_header();
    plat_set_wake_signals(1UL << win->UserPort->mp_SigBit);
    return 0;
}

static void close_main(void)
{
    chatlog_t *l, *nx;
    int i;
    if (qrwin) CloseWindow(qrwin);
    views_close_all();
    store_close_all();
    if (win) {
        ClearMenuStrip(win);
        CloseWindow(win);
    }
    win = NULL;
    if (menus) FreeMenus(menus);
    if (glist) FreeGadgets(glist);
    free(fnodes);
    for (i = 0; i < S.nfriends; i++) free(S.friends[i].ui);
    for (l = logs; l; l = nx) {
        nx = l->next;
        free_list(&l->lines);
        free(l);
    }
    pics_free();
    if (dri) FreeScreenDrawInfo(scr, dri);
    if (vi) FreeVisualInfo(vi);
    if (scr) UnlockPubScreen(NULL, scr);
}

static void about(void)
{
    struct EasyStruct es = {sizeof(struct EasyStruct), 0, (STRPTR) "About SteamyAmiga",
                            (STRPTR) "SteamyAmiga 0.1\n\nSteam friends, chat and store for the Amiga.\n"
                                     "Not made or supported by Valve.",
                            (STRPTR) "OK"};
    EasyRequestArgs(win, &es, NULL, NULL);
}

static void do_menu(UWORD code)
{
    while (code != MENUNULL) {
        struct MenuItem *it = ItemAddress(menus, code);
        if (!it) break;
        switch ((ULONG)GTMENUITEM_USERDATA(it)) {
        case M_QR: sign_in_qr(); break;
        case M_SIGNOUT: {
            int i;
            views_close_all();
            enable_header_buttons(0);
            GT_SetGadgetAttrs(g_friends, win, NULL, GTLV_Labels, ~0UL, TAG_DONE);
            for (i = 0; i < S.nfriends; i++) free(S.friends[i].ui);
            steam_disconnect(&S);
            steam_forget_login(&S);
            signed_in = 0;
            chat_with = 0;
            refresh_friends();
            draw_header();
            set_status("Signed out. Saved sign-in removed.");
            break;
        }
        case M_ABOUT: about(); break;
        case M_QUIT: quit = 1; break;
        case M_ONLINE: steam_set_state(&S, PS_ONLINE); break;
        case M_AWAY: steam_set_state(&S, PS_AWAY); break;
        case M_BUSY: steam_set_state(&S, PS_BUSY); break;
        case M_INVISIBLE: steam_set_state(&S, PS_INVISIBLE); break;
        case M_STORE: store_open(); break; /* no sign-in needed */
        case M_MY_PROFILE: case M_MY_GAMES: case M_FRIEND_PROFILE: case M_FRIEND_GAMES: {
            ULONG m = (ULONG)GTMENUITEM_USERDATA(it);
            uint64_t id = m == M_MY_PROFILE || m == M_MY_GAMES ? S.steamid : chat_with;
            if (!signed_in) set_status("Sign in first");
            else if (!id) set_status("Pick a friend first");
            else if (m == M_MY_PROFILE || m == M_FRIEND_PROFILE) views_profile_open(id);
            else views_library_open(id);
            break;
        }
        }
        code = it->NextSelect;
    }
}

static void send_line(void)
{
    struct StringInfo *si = g_input->SpecialInfo;
    char utf[1024];
    const char *text = (const char *)si->Buffer;
    if (!text[0]) return;
    if (!chat_with || !signed_in) {
        set_status("Pick a friend first");
        return;
    }
    latin1_to_utf8(text, utf, sizeof utf);
    if (steam_send_message(&S, chat_with, utf) == 0) log_add(chat_with, "You", utf);
    GT_SetGadgetAttrs(g_input, win, NULL, GTST_String, (ULONG) "", TAG_DONE);
    ActivateGadget(g_input, win, NULL);
}

static void handle_window(void)
{
    struct IntuiMessage *im;
    while (win && (im = GT_GetIMsg(win->UserPort))) {
        ULONG cls = im->Class;
        UWORD code = im->Code;
        struct Gadget *gad = im->IAddress;
        GT_ReplyIMsg(im);
        switch (cls) {
        case IDCMP_CLOSEWINDOW: quit = 1; break;
        case IDCMP_REFRESHWINDOW:
            GT_BeginRefresh(win);
            GT_EndRefresh(win, TRUE);
            draw_header();
            break;
        case IDCMP_MENUPICK: do_menu(code); break;
        case IDCMP_GADGETUP:
            if (gad->GadgetID == G_FRIENDS && code < friend_count) {
                show_chat(fnodes[code].id);
                refresh_friends();
            } else if (gad->GadgetID == G_INPUT) {
                send_line();
            } else if (gad->GadgetID == G_PROFILE && chat_with && signed_in) {
                views_profile_open(chat_with);
            } else if (gad->GadgetID == G_GAMES && chat_with && signed_in) {
                views_library_open(chat_with);
            }
            break;
        }
    }
    if (qrwin) {
        while ((im = GT_GetIMsg(qrwin->UserPort))) {
            ULONG cls = im->Class;
            GT_ReplyIMsg(im);
            if (cls == IDCMP_CLOSEWINDOW) {
                CloseWindow(qrwin);
                qrwin = NULL;
                break;
            }
        }
    }
}

#ifdef CRASH_TRAP
/* Debug builds: on a processor exception, write its number and the program counter to SYS:crash.txt
 * (with crash_report's own address, to find the offset in the disassembly), then stop. */
ULONG crash_vec, crash_pc;
void crash_report(void);
__asm__(".globl _crash_trap\n"
        "_crash_trap:\n"
        "  move.l (sp)+,_crash_vec\n"
        "  move.l 2(sp),_crash_pc\n"
        "  move.l #_crash_report,2(sp)\n"
        "  rte\n");
void crash_trap(void);
void crash_report(void)
{
    BPTR f = Open((STRPTR) "SYS:crash.txt", MODE_NEWFILE);
    if (f) {
        FPrintf(f, (STRPTR) "exception %ld pc %08lx crash_report %08lx\n", crash_vec, crash_pc,
                (ULONG)crash_report);
        Close(f);
    }
    Wait(0);
}
#endif

int main(void)
{
    steam_cb cb = {cb_status, cb_qr, cb_logged_on, cb_friends, cb_message, cb_typing, cb_disconnected,
                   cb_library, cb_profile};
    int rc = 20;
    (void)VERSION;
#ifdef CRASH_TRAP
    FindTask(NULL)->tc_TrapCode = (APTR)crash_trap;
#endif

    IntuitionBase = (struct IntuitionBase *)OpenLibrary((STRPTR) "intuition.library", 39);
    GfxBase = (struct GfxBase *)OpenLibrary((STRPTR) "graphics.library", 39);
    GadToolsBase = OpenLibrary((STRPTR) "gadtools.library", 39);
    if (!IntuitionBase || !GfxBase || !GadToolsBase) {
        Printf((STRPTR) "SteamyAmiga needs AmigaOS 3.0 or newer.\n");
        goto out;
    }
    if (open_main() < 0) goto out;
    steam_init(&S, &cb, NULL);
    if (plat_init() < 0) {
        struct EasyStruct es = {sizeof(struct EasyStruct), 0, (STRPTR) "SteamyAmiga", (STRPTR) "%s",
                                (STRPTR) "Quit"};
        EasyRequest(win, &es, NULL, (ULONG)plat_error());
        goto out;
    }

#if defined(VIEWS_DEMO) && VIEWS_DEMO == 3
    /* Test builds only: the real store's front page and one game's page, opened without clicks */
    store_open();
    store_game_open(620);
    set_status("Test build: store window and a game page");
    if (0)
#elif defined(VIEWS_DEMO)
    /* Test builds only: the profile and games windows filled with made-up data, no Steam account needed. */
    {
        static const char *names[] = {"Star Smuggler", "Turbo Kart 2000", "Castle of Ice", "Pinball Moonbase",
                                      "Moss Garden", "Robot Rally Cup", "Deep Sea Post", "Tiny Tank Wars"};
        int i;
        S.me.id = S.steamid = 0x0110000100000042ull;
        strcpy(S.me.name, "AmigaFan");
        S.me.state = PS_ONLINE;
        signed_in = 1;
        views_profile_open(S.me.id);
        S.profile.state = 1;
        S.profile.created = 1262304000u;
        strcpy(S.profile.real_name, "Amy");
        strcpy(S.profile.location, "Leeds, United Kingdom");
        strcpy(S.profile.headline, "Still running Workbench 3.1");
        strcpy(S.profile.summary, "Hello! I play old games on new machines and new games on old ones.\n\n"
                                  "- A1200, 68020, 8 MB Fast RAM\n- Caf\xc3\xa9 owner, chess player");
        S.library.id = S.me.id;
        S.library.state = 1;
        S.library.games = calloc(300, sizeof(game_t));
        for (i = 0; S.library.games && i < 300; i++) {
            game_t *g = &S.library.games[i];
            g->appid = (uint32_t)(10 * i + 10);
            if (i < 8) snprintf(g->name, sizeof g->name, "%s", names[i]);
            else snprintf(g->name, sizeof g->name, "%s %d", names[i % 8], i / 8 + 1);
            g->minutes = (uint32_t)((i * 7919) % 90000);
            g->minutes_2weeks = i % 37 == 0 ? (uint32_t)(i * 13 % 900) + 30 : 0;
            g->last_played = 1700000000u + (uint32_t)i * 86400u;
        }
        S.library.ngames = S.library.games ? 300 : 0;
        views_on_profile(&S.profile);
        views_library_open(S.me.id);
#if VIEWS_DEMO == 2
        {
            void views_demo_find(const char *text, int mode);
            views_demo_find("moss", 1);
        }
#endif
        set_status("Test build: made-up profile and games");
    }
    if (0)
#endif
    /* Sign in with the saved token if there is one, otherwise show a QR code. */
    if (ensure_connected() == 0) {
        if (steam_have_saved_login(&S)) steam_login_saved(&S);
        else steam_login_qr(&S);
    }

    rc = 0;
    while (!quit) {
        ULONG ws = 1UL << win->UserPort->mp_SigBit, qs = (qrwin ? 1UL << qrwin->UserPort->mp_SigBit : 0) | views_signals() | store_signals();
        int busy_pictures = 0;
        plat_set_wake_signals(ws | qs);
        /* While pictures are missing, don't sleep long: fetch one between Steam messages. */
        if (signed_in && S.ws.c && !tls_pending(S.ws.c)) busy_pictures = fetch_one_picture();
        if (S.connected) steam_poll(&S, busy_pictures ? 0 : 1000);
        else if (Wait(ws | qs | SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C) quit = 1;
        if (SetSignal(0, 0) & SIGBREAKF_CTRL_C) quit = 1;
        handle_window();
        views_handle();
        store_handle();
        if (want_qr) {
            want_qr = 0;
            show_qr(pending_qr);
        }
        if (login_failed) {
            login_failed = 0;
            if (!signed_in) set_status("Sign-in failed. Project > Sign in with QR code to try again.");
        }
    }

out:
    avatar_close(&AC);
    steam_disconnect(&S);
    plat_shutdown();
    close_main();
    if (GadToolsBase) CloseLibrary(GadToolsBase);
    if (GfxBase) CloseLibrary((struct Library *)GfxBase);
    if (IntuitionBase) CloseLibrary((struct Library *)IntuitionBase);
    return rc;
}
