/* What gui.c shares with the extra windows in views.c. */
#ifndef SA_GUI_H
#define SA_GUI_H

#include <exec/types.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <exec/lists.h>
#include "../src/avatar.h"
#include "../src/steam.h"

extern steam_t S;
extern avatar_conn_t AC;
extern struct Screen *scr;
extern struct DrawInfo *dri;
extern APTR vi;
extern struct TextAttr topaz8;

void set_status(const char *t);
void set_busy(int on);
const char *state_words(const friend_t *f);

/* The extra windows (views.c, store_ui.c) are all this size, with listviews V_CHARS letters wide. */
#define V_W 420
#define V_H 204
#define V_CHARS 46

typedef struct {
    struct Window *w;
    struct Gadget *glist, *lv;
    struct List lines;
    char title[80];
} view_t;

/* Helpers for them, in views.c */
int wleft(void);
int wtop(void);
void add_line(struct List *l, const char *latin1);
void free_lines(struct List *l);
void add_wrapped(struct List *l, const char *label, const char *utf8); /* label, then text wrapped under it */
void add_paragraphs(struct List *l, const char *utf8);                  /* text with line breaks, indented */
void fmt_num(unsigned long v, char *out, size_t n);                    /* 1234567 -> "1,234,567" */
struct Window *open_view(view_t *v, struct Gadget *glist, ULONG idcmp, int x, int y);
void close_view(view_t *v);

/* views.c: the profile window and the games window. One of each; asking for someone else reuses it. */
void views_profile_open(uint64_t id);
void views_library_open(uint64_t id);
void views_on_profile(const profile_t *p);     /* Steam callbacks: they only update windows already open */
void views_on_library(const library_t *l);
void views_friends_changed(void);
ULONG views_signals(void);                     /* to wait on */
void views_handle(void);                       /* after a wait */
void views_close_all(void);

/* store_ui.c: the store window (front-page lists and search) and a game's page. */
void store_open(void);
void store_game_open(uint32_t appid);
ULONG store_signals(void);
void store_handle(void);
void store_close_all(void);

#endif
