/* A Steam session: connect to a Steam server over a WebSocket, sign in with a QR code, friends list with
 * profile pictures, one-to-one chat, profiles and game libraries. It speaks Steam's own network messages (protobuf), not Valve's client.
 * Single-threaded: call steam_poll often. */
#ifndef SA_STEAM_H
#define SA_STEAM_H

#include <stdint.h>
#include "net.h"

enum { /* persona states */
    PS_OFFLINE = 0, PS_ONLINE = 1, PS_BUSY = 2, PS_AWAY = 3, PS_SNOOZE = 4,
    PS_TRADE = 5, PS_PLAY = 6, PS_INVISIBLE = 7
};

typedef struct {
    uint64_t id;
    int relationship;   /* 3 = friend, 2 = they invited you, 4 = you invited them */
    int state;          /* PS_* */
    uint32_t appid;     /* game being played, 0 if none */
    char name[64];      /* UTF-8 */
    char game[64];
    char avatar[41];    /* the picture's hash in hex ("" = none yet); see avatar.h */
    uint32_t last_online; /* Unix time they were last seen online; 0 = not known */
    int unread;         /* for the UI */
    void *ui;           /* for the UI (its copy of the picture) */
} friend_t;

typedef struct {
    uint32_t appid;
    uint32_t minutes;        /* played in all */
    uint32_t minutes_2weeks; /* played in the last two weeks */
    uint32_t last_played;    /* Unix time; 0 = never, or not known */
    char name[64];           /* UTF-8 */
} game_t;

#define STEAM_MAX_GAMES 5000 /* more than almost anyone owns; a list past this is cut short */

/* Someone's games. One at a time: asking for another person's replaces it. */
typedef struct {
    uint64_t id;     /* whose */
    int state;       /* 0 = asked, 1 = here, -1 = Steam wouldn't say (their games are private, or an error) */
    game_t *games;
    int ngames;
} library_t;

/* Someone's profile, as far as they made it public. One at a time, like library_t. */
typedef struct {
    uint64_t id;
    int state;               /* as in library_t */
    uint32_t created;        /* when the account was made, Unix time; 0 = not known */
    char real_name[64];      /* all UTF-8 */
    char location[160];      /* "city, state, country", whatever of it they filled in */
    char headline[128];
    char summary[2048];      /* "about me", BBCode tags taken out; can have line breaks */
} profile_t;

typedef struct {
    void (*status)(void *u, const char *text);              /* progress, in words */
    void (*qr)(void *u, const char *url);                    /* show this as a QR code */
    void (*logged_on)(void *u, int eresult);                 /* 1 = OK */
    void (*friends_changed)(void *u);
    void (*message)(void *u, uint64_t from, const char *text, int echo); /* echo: sent by you elsewhere */
    void (*typing)(void *u, uint64_t from);
    void (*disconnected)(void *u, const char *why);
    void (*library)(void *u, const library_t *l);           /* s->library arrived, or was refused */
    void (*profile)(void *u, const profile_t *p);           /* s->profile arrived, or was refused */
} steam_cb;

typedef struct {
    uint64_t id;
    int kind;
    uint64_t target; /* who it is about, for jobs that are about someone */
} job_t;

#define STEAM_MAX_SERVERS 16

typedef struct steam {
    ws_t ws;
    steam_cb cb;
    void *u;
    int connected, logged_on, want_online;
    uint64_t steamid;
    int32_t session;
    uint64_t next_job;
    job_t jobs[16];
    /* Steam's servers, from its directory; on "try another server" we move to the next */
    char servers[STEAM_MAX_SERVERS][96];
    int nservers, server;
    int retries;
    /* QR sign-in in progress */
    uint64_t auth_client_id;
    uint8_t auth_request_id[64];
    int auth_request_len;
    uint32_t auth_poll_ms, auth_poll_at;
    int auth_polling, auth_active;
    char account[64];
    char refresh_token[1024];
    /* heartbeat */
    uint32_t hb_ms, hb_at;
    /* friends, and you */
    friend_t *friends;
    int nfriends;
    friend_t me;
    library_t library;
    profile_t profile;
} steam_t;

void steam_init(steam_t *s, const steam_cb *cb, void *user);
/* Finds a Steam server and connects. 0 = ok. */
int steam_connect(steam_t *s);
/* Saved sign-in (the token from an earlier QR sign-in). 1 if there is one. */
int steam_have_saved_login(steam_t *s);
int steam_login_saved(steam_t *s);
void steam_forget_login(steam_t *s);
int steam_login_qr(steam_t *s);
/* Does the work: reads messages, sends heartbeats, polls sign-in, moves to another server when Steam asks.
 * Waits at most timeout_ms. -1 if disconnected for good. */
int steam_poll(steam_t *s, int timeout_ms);
int steam_send_message(steam_t *s, uint64_t to, const char *text);
int steam_set_state(steam_t *s, int state);
/* Ask for someone's games (who = s->steamid for your own) or profile; the answer comes through cb.library
 * or cb.profile. Asking for a profile also asks for that person's games. */
int steam_request_library(steam_t *s, uint64_t who);
int steam_request_profile(steam_t *s, uint64_t who);
friend_t *steam_friend(steam_t *s, uint64_t id);
void steam_disconnect(steam_t *s);

#endif
