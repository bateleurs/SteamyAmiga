#include "steam.h"
#include "util.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Message numbers (EMsg) */
#define EMSG_MULTI 1
#define EMSG_SERVICE_METHOD 146
#define EMSG_SERVICE_METHOD_RESPONSE 147
#define EMSG_SERVICE_METHOD_CALL 151
#define EMSG_HEARTBEAT 703
#define EMSG_LOGOFF 706
#define EMSG_CHANGE_STATUS 716
#define EMSG_LOGON_RESPONSE 751
#define EMSG_LOGGED_OFF 757
#define EMSG_PERSONA_STATE 766
#define EMSG_FRIENDS_LIST 767
#define EMSG_REQUEST_FRIEND_DATA 815
#define EMSG_LOGON 5514
#define EMSG_FRIEND_PROFILE_INFO 7535
#define EMSG_FRIEND_PROFILE_INFO_RESPONSE 7536
#define EMSG_SERVICE_CALL_NONAUTHED 9804
#define EMSG_HELLO 9805

#define PROTO_MASK 0x80000000u
#define PROTOCOL_VERSION 65580
#define OS_TYPE 16 /* Steam has no number for AmigaOS; this is the one most clients send */
#define DEVICE_NAME "Amiga 1200 (SteamyAmiga)"
#define PERSONA_FLAGS (1 | 2 | 16 | 64 | 256) /* status, name, presence (with the picture), last seen, game info */

#define ERESULT_OK 1
#define ERESULT_TRY_ANOTHER_CM 48
#define ERESULT_SERVICE_UNAVAILABLE 20
#define MAX_RETRIES 6

enum { JOB_NONE, JOB_QR_BEGIN, JOB_POLL, JOB_SEND_MSG, JOB_LIBRARY };

static int debug = -1;

static void dbg(const char *fmt, ...)
{
    va_list ap;
    if (debug < 0) debug = getenv("STEAMY_DEBUG") != NULL;
    if (!debug) return;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

static void say(steam_t *s, const char *fmt, ...)
{
    char t[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    if (s->cb.status) s->cb.status(s->u, t);
}

void steam_init(steam_t *s, const steam_cb *cb, void *user)
{
    memset(s, 0, sizeof *s);
    if (cb) s->cb = *cb;
    s->u = user;
    s->next_job = 1;
}

/* ---------- sending ---------- */

static int send_msg(steam_t *s, uint32_t emsg, const char *job_name, uint64_t jobid, const buf_t *body)
{
    buf_t hdr, out;
    int r;
    buf_init(&hdr);
    buf_init(&out);
    if (s->steamid) pb_fixed64(&hdr, 1, s->steamid);
    else if (emsg == EMSG_LOGON) pb_fixed64(&hdr, 1, 0x0110000100000000ull); /* individual, desktop, no account yet */
    if (s->session) pb_sint32(&hdr, 2, s->session);
    if (jobid) pb_fixed64(&hdr, 10, jobid);
    if (job_name) pb_string(&hdr, 12, job_name);
    buf_u32le(&out, emsg | PROTO_MASK);
    buf_u32le(&out, (uint32_t)hdr.len);
    buf_put(&out, hdr.data, hdr.len);
    if (body) buf_put(&out, body->data, body->len);
    dbg("> %u %s\n", (unsigned)emsg, job_name ? job_name : "");
    r = out.oom ? -1 : ws_send(&s->ws, out.data, out.len);
    buf_free(&hdr);
    buf_free(&out);
    return r;
}

static int call_about(steam_t *s, const char *method, const buf_t *body, int kind, uint64_t target)
{
    uint64_t id = s->next_job++;
    int i;
    for (i = 0; i < 16; i++)
        if (s->jobs[i].kind == JOB_NONE) {
            s->jobs[i].id = id;
            s->jobs[i].kind = kind;
            s->jobs[i].target = target;
            break;
        }
    return send_msg(s, s->logged_on ? EMSG_SERVICE_METHOD_CALL : EMSG_SERVICE_CALL_NONAUTHED, method, id, body);
}

static int call(steam_t *s, const char *method, const buf_t *body, int kind)
{
    return call_about(s, method, body, kind, 0);
}

static int take_job(steam_t *s, uint64_t id, uint64_t *target)
{
    int i;
    for (i = 0; i < 16; i++)
        if (s->jobs[i].kind != JOB_NONE && s->jobs[i].id == id) {
            int k = s->jobs[i].kind;
            s->jobs[i].kind = JOB_NONE;
            *target = s->jobs[i].target;
            return k;
        }
    return JOB_NONE;
}

/* ---------- connecting ---------- */

/* "host:port" with nothing in it that could change the request we build from it. */
static int good_endpoint(const char *p, size_t n)
{
    size_t i, colon = 0;
    for (i = 0; i < n; i++) {
        char c = p[i];
        if (c == ':' && !colon && i > 0) colon = i;
        else if (colon ? !(c >= '0' && c <= '9')
                       : !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-'))
            return 0;
    }
    return colon && colon + 1 < n && n - colon <= 6;
}

/* Steam's directory lists its WebSocket servers, best first. */
static int load_servers(steam_t *s)
{
    buf_t body;
    const char *p;
    int st;
    buf_init(&body);
    st = https_get("api.steampowered.com", "/ISteamDirectory/GetCMListForConnect/v1/?cellid=0&cmtype=websockets", &body);
    s->nservers = 0;
    if (st == 200 && body.data) {
        p = (const char *)body.data;
        while (s->nservers < STEAM_MAX_SERVERS && (p = strstr(p, "\"endpoint\":\""))) {
            const char *e;
            p += 12;
            e = strchr(p, '"');
            if (!e) break;
            if ((size_t)(e - p) < sizeof s->servers[0] && good_endpoint(p, (size_t)(e - p))) {
                memcpy(s->servers[s->nservers], p, (size_t)(e - p));
                s->servers[s->nservers][e - p] = 0;
                s->nservers++;
            }
            p = e;
        }
    }
    if (st >= 0 && !s->nservers) plat_set_error("HTTP %d, %u bytes, no servers in it", st, (unsigned)body.len);
    buf_free(&body);
    s->server = 0;
    return s->nservers ? 0 : -1;
}

static int connect_to(steam_t *s, int idx)
{
    char host[96];
    char *colon;
    int port;
    buf_t hello;
    memcpy(host, s->servers[idx], sizeof host);
    colon = strchr(host, ':');
    port = colon ? atoi(colon + 1) : 443;
    if (colon) *colon = 0;
    say(s, "Connecting to %s...", host);
    if (ws_connect(&s->ws, host, port, "/cmsocket/") < 0) {
        say(s, "Could not connect to %s (%s)", host, plat_error());
        return -1;
    }
    s->connected = 1;
    s->logged_on = 0;
    s->steamid = 0;
    s->session = 0;
    memset(s->jobs, 0, sizeof s->jobs);
    buf_init(&hello);
    pb_varint(&hello, 1, PROTOCOL_VERSION);
    send_msg(s, EMSG_HELLO, NULL, 0, &hello);
    buf_free(&hello);
    say(s, "Connected");
    return 0;
}

int steam_connect(steam_t *s)
{
    int i;
    say(s, "Finding a Steam server...");
    if (load_servers(s) < 0) {
        say(s, "Could not reach Steam's server list (%s)", plat_error());
        return -1;
    }
    for (i = 0; i < s->nservers && i < 3; i++) {
        s->server = i;
        if (connect_to(s, i) == 0) return 0;
    }
    return -1;
}

/* Moves to the next server and carries on: signs in again with the token, or keeps polling the QR sign-in
 * (that lives on Steam's side, not on one server). */
static int reconnect(steam_t *s, const char *why)
{
    int tries;
    ws_close(&s->ws);
    s->connected = s->logged_on = 0;
    if (++s->retries > MAX_RETRIES || !s->nservers) return -1;
    say(s, "%s; trying another Steam server...", why);
    for (tries = 0; tries < s->nservers; tries++) {
        s->server = (s->server + 1) % s->nservers;
        if (connect_to(s, s->server) == 0) break;
    }
    if (!s->connected) return -1;
    if (s->refresh_token[0]) return steam_login_saved(s);
    if (s->auth_active) {
        s->auth_polling = 1;
        s->auth_poll_at = plat_ms();
    }
    return 0;
}

/* ---------- saved sign-in ---------- */

static void login_path(char *p, size_t n) { snprintf(p, n, "%slogin", plat_data_dir()); }

static void save_login(steam_t *s)
{
    char path[256];
    FILE *f;
    login_path(path, sizeof path);
    f = plat_fopen_private(path);
    if (!f) {
        say(s, "Could not save the sign-in in %s", path);
        return;
    }
    fprintf(f, "%s\n%s\n", s->account, s->refresh_token);
    fclose(f);
}

static void chomp(char *t)
{
    size_t n = strlen(t);
    while (n && (t[n - 1] == '\n' || t[n - 1] == '\r')) t[--n] = 0;
}

int steam_have_saved_login(steam_t *s)
{
    char path[256];
    FILE *f;
    login_path(path, sizeof path);
    f = fopen(path, "r");
    if (!f) return 0;
    s->account[0] = s->refresh_token[0] = 0;
    if (fgets(s->account, sizeof s->account, f)) chomp(s->account);
    if (fgets(s->refresh_token, sizeof s->refresh_token, f)) chomp(s->refresh_token);
    fclose(f);
    return s->account[0] && s->refresh_token[0];
}

void steam_forget_login(steam_t *s)
{
    char path[256];
    login_path(path, sizeof path);
    remove(path);
    /* The token stays valid at Steam until it expires: "Sign out everywhere" in Steam Guard's settings ends it. */
    memset(s->refresh_token, 0, sizeof s->refresh_token);
    memset(s->account, 0, sizeof s->account);
}

int steam_login_saved(steam_t *s)
{
    buf_t b, ip;
    int r;
    say(s, "Signing in as %s...", s->account);
    buf_init(&b);
    buf_init(&ip);
    pb_varint(&b, 1, PROTOCOL_VERSION);
    pb_varint(&b, 3, 0);                    /* cell */
    pb_varint(&b, 5, 1771);                 /* client package version */
    pb_string(&b, 6, "english");
    pb_varint(&b, 7, OS_TYPE);
    pb_varint(&b, 8, 1);                    /* remember */
    pb_varint(&ip, 1, 0xBAADF00Du);         /* private IP, "obfuscated": 0 ^ mask */
    pb_msg(&b, 11, &ip);
    pb_varint(&b, 33, 2);                   /* chat mode: new chat */
    pb_string(&b, 50, s->account);
    pb_string(&b, 108, s->refresh_token);   /* access token */
    s->steamid = 0;
    r = send_msg(s, EMSG_LOGON, NULL, 0, &b);
    buf_free(&b);
    buf_free(&ip);
    return r;
}

/* ---------- sign-in with a QR code ---------- */

int steam_login_qr(steam_t *s)
{
    buf_t b, d;
    int r;
    buf_init(&b);
    buf_init(&d);
    pb_string(&b, 1, DEVICE_NAME);
    pb_varint(&b, 2, 1); /* platform: Steam client */
    pb_string(&d, 1, DEVICE_NAME);
    pb_varint(&d, 2, 1);
    pb_sint32(&d, 3, OS_TYPE);
    pb_msg(&b, 3, &d);
    pb_string(&b, 4, "Client");
    r = call(s, "Authentication.BeginAuthSessionViaQR#1", &b, JOB_QR_BEGIN);
    buf_free(&b);
    buf_free(&d);
    s->auth_active = 1;
    say(s, "Asking Steam for a QR code...");
    return r;
}

static void start_polling(steam_t *s, uint32_t interval_ms)
{
    s->auth_poll_ms = interval_ms > 500 && interval_ms <= 60000 ? interval_ms : 5000;
    s->auth_poll_at = plat_ms() + s->auth_poll_ms;
    s->auth_polling = 1;
}

static void poll_auth(steam_t *s)
{
    buf_t b;
    buf_init(&b);
    pb_varint(&b, 1, s->auth_client_id);
    pb_bytes(&b, 2, s->auth_request_id, (size_t)s->auth_request_len);
    call(s, "Authentication.PollAuthSessionStatus#1", &b, JOB_POLL);
    buf_free(&b);
    s->auth_polling = 0; /* re-armed when the answer comes */
}

static void on_qr_begin(steam_t *s, const uint8_t *p, size_t n)
{
    pb_reader_t r;
    uint32_t interval_ms = 5000;
    pb_reader_init(&r, p, n);
    while (pb_next(&r)) {
        if (r.field == 1) s->auth_client_id = r.v;
        else if (r.field == 2 && r.data) {
            char *url = pb_strdup(&r);
            if (url && s->cb.qr) s->cb.qr(s->u, url);
            free(url);
        } else if (r.field == 3 && r.data && r.len <= sizeof s->auth_request_id) {
            memcpy(s->auth_request_id, r.data, r.len);
            s->auth_request_len = (int)r.len;
        } else if (r.field == 4) interval_ms = pb_float_ms(&r);
    }
    say(s, "Scan the QR code with the Steam app on your phone");
    start_polling(s, interval_ms);
}

static int printable(const char *t)
{
    for (; *t; t++)
        if ((unsigned char)*t < 0x21 || (unsigned char)*t > 0x7e) return 0;
    return 1;
}

static void on_poll(steam_t *s, const uint8_t *p, size_t n)
{
    pb_reader_t r;
    int got = 0;
    pb_reader_init(&r, p, n);
    while (pb_next(&r)) {
        if (r.field == 1 && r.v) s->auth_client_id = r.v;
        else if (r.field == 2 && r.data) {
            char *url = pb_strdup(&r);
            if (url && s->cb.qr) s->cb.qr(s->u, url);
            free(url);
        } else if (r.field == 3 && r.data && r.len < sizeof s->refresh_token) {
            memcpy(s->refresh_token, r.data, r.len);
            s->refresh_token[r.len] = 0;
            got = 1;
        } else if (r.field == 5 && r.v) {
            say(s, "Approve the sign-in in the Steam app");
        } else if (r.field == 6 && r.data && r.len < sizeof s->account) {
            memcpy(s->account, r.data, r.len);
            s->account[r.len] = 0;
        }
    }
    if (got && (!s->refresh_token[0] || !printable(s->refresh_token) || !printable(s->account))) {
        /* they are saved one per line, and sent back to Steam: nothing odd in them */
        memset(s->refresh_token, 0, sizeof s->refresh_token);
        memset(s->account, 0, sizeof s->account);
        s->auth_active = 0;
        say(s, "Steam sent a sign-in this program can't use");
        if (s->cb.logged_on) s->cb.logged_on(s->u, 2);
        return;
    }
    if (got) {
        s->auth_active = 0;
        save_login(s);
        steam_login_saved(s);
    } else {
        start_polling(s, s->auth_poll_ms);
    }
}

/* ---------- answers ---------- */

static void request_persona(steam_t *s, const uint64_t *ids, int n)
{
    buf_t req;
    int i;
    if (n <= 0) return;
    buf_init(&req);
    pb_varint(&req, 1, PERSONA_FLAGS);
    for (i = 0; i < n; i++) pb_fixed64(&req, 2, ids[i]);
    send_msg(s, EMSG_REQUEST_FRIEND_DATA, NULL, 0, &req);
    buf_free(&req);
}

static int on_logon(steam_t *s, const uint8_t *p, size_t n, uint64_t sid, int32_t sess)
{
    pb_reader_t r;
    int eresult = 2, hb = 9;
    pb_reader_init(&r, p, n);
    while (pb_next(&r)) {
        if (r.field == 1) eresult = (int)r.v;
        else if (r.field == 3 && r.v) hb = (int)r.v;
    }
    dbg("logon response %d (we %s a logon)\n", eresult, s->refresh_token[0] ? "sent" : "did not send");
    if (eresult == ERESULT_TRY_ANOTHER_CM || eresult == ERESULT_SERVICE_UNAVAILABLE) return eresult;
    if (eresult == ERESULT_OK) {
        s->steamid = sid;
        s->session = sess;
        s->logged_on = 1;
        s->retries = 0;
        if (hb < 5 || hb > 600) hb = 9;
        s->hb_ms = (uint32_t)hb * 1000;
        s->hb_at = plat_ms() + s->hb_ms;
        s->me.id = sid;
        steam_set_state(s, s->want_online ? s->want_online : PS_ONLINE);
        request_persona(s, &sid, 1);
        say(s, "Signed in");
    } else {
        say(s, "Steam said no to the sign-in (error %d)", eresult);
        if (eresult == 5 || eresult == 84 || eresult == 88) steam_forget_login(s); /* bad/expired token */
    }
    if (s->cb.logged_on) s->cb.logged_on(s->u, eresult);
    return 0;
}

friend_t *steam_friend(steam_t *s, uint64_t id)
{
    int i;
    if (id && id == s->me.id) return &s->me;
    for (i = 0; i < s->nfriends; i++)
        if (s->friends[i].id == id) return &s->friends[i];
    return NULL;
}

static friend_t *add_friend(steam_t *s, uint64_t id)
{
    friend_t *f = steam_friend(s, id), *nf;
    if (f) return f;
    nf = realloc(s->friends, sizeof(friend_t) * (size_t)(s->nfriends + 1));
    if (!nf) return NULL;
    s->friends = nf;
    f = &s->friends[s->nfriends++];
    memset(f, 0, sizeof *f);
    f->id = id;
    return f;
}

static void on_friends_list(steam_t *s, const uint8_t *p, size_t n)
{
    pb_reader_t r;
    uint64_t *ask = NULL;
    int nask = 0;
    pb_reader_init(&r, p, n);
    while (pb_next(&r)) {
        if (r.field == 2 && r.data) {
            pb_reader_t e;
            uint64_t id = 0;
            int rel = 0;
            pb_reader_init(&e, r.data, r.len);
            while (pb_next(&e)) {
                if (e.field == 1) id = e.v;
                else if (e.field == 2) rel = (int)e.v;
            }
            /* only people (account type 1); groups come in the same list */
            if (((id >> 52) & 0xf) != 1) continue;
            if (rel == 0) {
                int i;
                for (i = 0; i < s->nfriends; i++)
                    if (s->friends[i].id == id) {
                        s->friends[i] = s->friends[--s->nfriends];
                        break;
                    }
            } else {
                friend_t *f = add_friend(s, id);
                uint64_t *na;
                if (f) f->relationship = rel;
                na = realloc(ask, sizeof *ask * (size_t)(nask + 1));
                if (na) { ask = na; ask[nask++] = id; }
            }
        }
    }
    /* ask in batches so no one message gets too big */
    {
        int i;
        for (i = 0; i < nask; i += 100) request_persona(s, ask + i, nask - i < 100 ? nask - i : 100);
    }
    free(ask);
    if (s->cb.friends_changed) s->cb.friends_changed(s->u);
}

static void copy_str(char *dst, size_t dsz, const pb_reader_t *r)
{
    size_t n = r->len < dsz - 1 ? r->len : dsz - 1;
    memcpy(dst, r->data, n);
    dst[n] = 0;
}

static void on_persona(steam_t *s, const uint8_t *p, size_t n)
{
    pb_reader_t r;
    int changed = 0;
    pb_reader_init(&r, p, n);
    while (pb_next(&r)) {
        if (r.field == 2 && r.data) {
            pb_reader_t e;
            friend_t tmp, *f;
            int have_state = 0, have_name = 0, have_game = 0, have_app = 0, have_avatar = 0, have_seen = 0;
            memset(&tmp, 0, sizeof tmp);
            pb_reader_init(&e, r.data, r.len);
            while (pb_next(&e)) {
                if (e.field == 1) tmp.id = e.v;
                else if (e.field == 2) { tmp.state = (int)e.v; have_state = 1; }
                else if (e.field == 3) { tmp.appid = (uint32_t)e.v; have_app = 1; }
                else if (e.field == 15 && e.data) { copy_str(tmp.name, sizeof tmp.name, &e); have_name = 1; }
                else if (e.field == 31 && e.data) {
                    if (e.len == 20) hex_encode(e.data, 20, tmp.avatar);
                    have_avatar = 1;
                } else if (e.field == 55 && e.data) { copy_str(tmp.game, sizeof tmp.game, &e); have_game = 1; }
                else if ((e.field == 45 || e.field == 47) && !e.data) { /* last log-off, last seen online */
                    if ((uint32_t)e.v > tmp.last_online) tmp.last_online = (uint32_t)e.v;
                    have_seen = 1;
                }
            }
            f = steam_friend(s, tmp.id);
            if (!f) continue;
            if (have_state) f->state = tmp.state;
            if (have_name) memcpy(f->name, tmp.name, sizeof f->name);
            if (have_app) {
                f->appid = tmp.appid;
                if (!tmp.appid) f->game[0] = 0;
            }
            if (have_game) memcpy(f->game, tmp.game, sizeof f->game);
            if (have_avatar) memcpy(f->avatar, tmp.avatar, sizeof f->avatar);
            if (have_seen) f->last_online = tmp.last_online;
            changed = 1;
        }
    }
    if (changed && s->cb.friends_changed) s->cb.friends_changed(s->u);
}

static void on_incoming_chat(steam_t *s, const uint8_t *p, size_t n)
{
    pb_reader_t r;
    uint64_t from = 0;
    int type = 1, echo = 0;
    char *text = NULL, *plain = NULL;
    pb_reader_init(&r, p, n);
    while (pb_next(&r)) {
        if (r.field == 1) from = r.v;
        else if (r.field == 2) type = (int)r.v;
        else if (r.field == 4 && r.data) { free(text); text = pb_strdup(&r); }
        else if (r.field == 7) echo = (int)r.v;
        else if (r.field == 8 && r.data) { free(plain); plain = pb_strdup(&r); }
    }
    if (type == 2) {
        if (s->cb.typing) s->cb.typing(s->u, from);
    } else if (type == 1 && (plain || text)) {
        friend_t *f = steam_friend(s, from);
        if (f && !echo) f->unread++;
        if (s->cb.message) s->cb.message(s->u, from, plain ? plain : text, echo);
    }
    free(text);
    free(plain);
}

/* ---------- games and profiles ---------- */

int steam_request_library(steam_t *s, uint64_t who)
{
    buf_t b;
    int r;
    free(s->library.games);
    memset(&s->library, 0, sizeof s->library);
    s->library.id = who;
    if (!s->logged_on) {
        s->library.state = -1;
        return -1;
    }
    buf_init(&b);
    pb_fixed64(&b, 1, who);
    pb_varint(&b, 2, 1);       /* with names */
    pb_varint(&b, 3, 1);       /* and free games they have played */
    pb_varint(&b, 6, 0);       /* and games Steam has not reviewed yet */
    pb_string(&b, 7, "english");
    r = call_about(s, "Player.GetOwnedGames#1", &b, JOB_LIBRARY, who);
    buf_free(&b);
    return r;
}

static void library_answer(steam_t *s, uint64_t who, int eresult, const uint8_t *p, size_t n)
{
    library_t *l = &s->library;
    pb_reader_t r;
    int cap = 0;
    if (who != l->id || l->state != 0) return; /* someone else's, asked for before this person's */
    if (eresult != ERESULT_OK) {
        l->state = -1;
        if (s->cb.library) s->cb.library(s->u, l);
        return;
    }
    pb_reader_init(&r, p, n);
    while (pb_next(&r)) {
        pb_reader_t e;
        game_t *g;
        if (r.field != 2 || !r.data) continue;
        if (l->ngames >= STEAM_MAX_GAMES) break;
        if (l->ngames == cap) {
            int more = cap ? cap * 2 : 64;
            game_t *ng;
            if (more > STEAM_MAX_GAMES) more = STEAM_MAX_GAMES;
            ng = realloc(l->games, sizeof *ng * (size_t)more);
            if (!ng) break; /* out of memory: show what fitted */
            l->games = ng;
            cap = more;
        }
        g = &l->games[l->ngames];
        memset(g, 0, sizeof *g);
        pb_reader_init(&e, r.data, r.len);
        while (pb_next(&e)) {
            int32_t v = (int32_t)e.v; /* int32 fields: a negative number would be nonsense */
            if (e.data) {
                if (e.field == 2) copy_str(g->name, sizeof g->name, &e);
                continue;
            }
            if (e.field == 1) g->appid = (uint32_t)e.v;
            else if (e.field == 3) g->minutes_2weeks = v > 0 ? (uint32_t)v : 0;
            else if (e.field == 4) g->minutes = v > 0 ? (uint32_t)v : 0;
            else if (e.field == 11) g->last_played = (uint32_t)e.v;
        }
        if (!g->name[0]) snprintf(g->name, sizeof g->name, "App %lu", (unsigned long)g->appid);
        l->ngames++;
    }
    l->state = 1;
    if (s->cb.library) s->cb.library(s->u, l);
}

int steam_request_profile(steam_t *s, uint64_t who)
{
    buf_t b;
    int r;
    memset(&s->profile, 0, sizeof s->profile);
    s->profile.id = who;
    if (!s->logged_on) {
        s->profile.state = -1;
        return -1;
    }
    request_persona(s, &who, 1); /* fresh status and "last online" */
    buf_init(&b);
    pb_fixed64(&b, 1, who);
    r = send_msg(s, EMSG_FRIEND_PROFILE_INFO, NULL, 0, &b);
    buf_free(&b);
    steam_request_library(s, who);
    return r;
}

static void add_part(char *dst, size_t dsz, const pb_reader_t *r)
{
    char part[64];
    size_t have = strlen(dst);
    copy_str(part, sizeof part, r);
    if (!part[0]) return;
    snprintf(dst + have, dsz - have, "%s%s", have ? ", " : "", part);
}

static void on_profile(steam_t *s, const uint8_t *p, size_t n)
{
    profile_t *pr = &s->profile, got;
    pb_reader_t r;
    int eresult = 2;
    memset(&got, 0, sizeof got);
    pb_reader_init(&r, p, n);
    while (pb_next(&r)) {
        if (!r.data) {
            if (r.field == 1) eresult = (int)r.v;
            else if (r.field == 2) got.id = r.v;
            else if (r.field == 3) got.created = (uint32_t)r.v;
            continue;
        }
        if (r.field == 4) copy_str(got.real_name, sizeof got.real_name, &r);
        else if (r.field >= 5 && r.field <= 7) add_part(got.location, sizeof got.location, &r); /* city, state, country */
        else if (r.field == 8) copy_str(got.headline, sizeof got.headline, &r);
        else if (r.field == 9) copy_str(got.summary, sizeof got.summary, &r);
    }
    if (got.id != pr->id || pr->state != 0) return;
    if (eresult != ERESULT_OK) {
        pr->state = -1;
    } else {
        got.state = 1;
        strip_bbcode(got.summary);
        strip_bbcode(got.headline);
        *pr = got;
    }
    if (s->cb.profile) s->cb.profile(s->u, pr);
}

/* Returns an EResult that means "move to another server", or 0. inside_multi: this message came out of
 * a Multi; a Multi inside a Multi is skipped (Steam never sends one, and nesting without end would
 * overflow the stack). */
static int handle(steam_t *s, const uint8_t *p, size_t n, int inside_multi);

static int on_multi(steam_t *s, const uint8_t *p, size_t n)
{
    pb_reader_t r;
    uint32_t unzipped = 0;
    const uint8_t *body = NULL;
    size_t blen = 0;
    buf_t tmp;
    int move = 0;
    pb_reader_init(&r, p, n);
    while (pb_next(&r)) {
        if (r.field == 1) unzipped = (uint32_t)r.v;
        else if (r.field == 2 && r.data) { body = r.data; blen = r.len; }
    }
    if (!body) return 0;
    buf_init(&tmp);
    tmp.limit = WS_MAX_MESSAGE; /* a small packed message can unpack to more than the machine has */
    if (unzipped) {
        if (unzipped > WS_MAX_MESSAGE || gunzip(body, blen, &tmp) < 0) { buf_free(&tmp); say(s, "Bad packed message from Steam"); return 0; }
        body = tmp.data;
        blen = tmp.len;
    }
    while (blen >= 4 && !move) {
        uint32_t len = rd_u32le(body);
        if (len > blen - 4) break;
        move = handle(s, body + 4, len, 1);
        body += 4 + len;
        blen -= 4 + len;
    }
    buf_free(&tmp);
    return move;
}

static int handle(steam_t *s, const uint8_t *p, size_t n, int inside_multi)
{
    uint32_t emsg, hlen;
    pb_reader_t r;
    uint64_t sid = 0, jobtarget = 0;
    int32_t sess = 0;
    int eresult = 1;
    char jobname[96] = "";
    const uint8_t *body;
    size_t blen;

    if (n < 8) return 0;
    emsg = rd_u32le(p);
    if (!(emsg & PROTO_MASK)) {
        dbg("< %u (old-style, skipped)\n", (unsigned)emsg);
        return 0;
    }
    emsg &= ~PROTO_MASK;
    hlen = rd_u32le(p + 4);
    if (hlen > n - 8) return 0;
    pb_reader_init(&r, p + 8, hlen);
    while (pb_next(&r)) {
        if (r.field == 1) sid = r.v;
        else if (r.field == 2) sess = (int32_t)r.v;
        else if (r.field == 11) jobtarget = r.v;
        else if (r.field == 12 && r.data) copy_str(jobname, sizeof jobname, &r);
        else if (r.field == 13) eresult = (int)r.v;
    }
    body = p + 8 + hlen;
    blen = n - 8 - hlen;
    if (emsg != EMSG_MULTI) dbg("< %u %s eresult %d\n", (unsigned)emsg, jobname, eresult);

    switch (emsg) {
    case EMSG_MULTI: return inside_multi ? 0 : on_multi(s, body, blen);
    case EMSG_LOGON_RESPONSE: return on_logon(s, body, blen, sid, sess);
    case EMSG_LOGGED_OFF: {
        pb_reader_t b;
        int why = 0;
        pb_reader_init(&b, body, blen);
        while (pb_next(&b)) if (b.field == 1) why = (int)b.v;
        if (why == ERESULT_TRY_ANOTHER_CM || why == ERESULT_SERVICE_UNAVAILABLE) return why;
        s->logged_on = 0;
        if (s->cb.disconnected) {
            char t[64];
            snprintf(t, sizeof t, "Signed out by Steam (error %d)", why);
            s->cb.disconnected(s->u, t);
        }
        break;
    }
    case EMSG_FRIENDS_LIST: on_friends_list(s, body, blen); break;
    case EMSG_PERSONA_STATE: on_persona(s, body, blen); break;
    case EMSG_FRIEND_PROFILE_INFO_RESPONSE: on_profile(s, body, blen); break;
    case EMSG_SERVICE_METHOD:
        if (!strcmp(jobname, "FriendMessagesClient.IncomingMessage#1")) on_incoming_chat(s, body, blen);
        break;
    case EMSG_SERVICE_METHOD_RESPONSE: {
        uint64_t about = 0;
        int kind = take_job(s, jobtarget, &about);
        if (kind == JOB_LIBRARY) {
            library_answer(s, about, eresult, body, blen);
        } else if (kind == JOB_POLL) {
            if (eresult == ERESULT_OK) {
                s->retries = 0; /* Steam drops connections that have not signed in after a minute or so:
                                   moving on is normal while the QR code waits, not a failure */
                on_poll(s, body, blen);
            }
            else if (eresult == 9 || eresult == 27) { /* expired: a new QR code */
                say(s, "The QR code expired; here is a new one");
                steam_login_qr(s);
            } else {
                start_polling(s, s->auth_poll_ms);
            }
        } else if (eresult != ERESULT_OK) {
            say(s, "Steam answered with error %d", eresult);
            if (kind == JOB_QR_BEGIN && s->cb.logged_on) s->cb.logged_on(s->u, eresult);
        } else if (kind == JOB_QR_BEGIN) {
            on_qr_begin(s, body, blen);
        }
        break;
    }
    default: break;
    }
    return 0;
}

int steam_poll(steam_t *s, int timeout_ms)
{
    uint32_t now = plat_ms();
    int wait = timeout_ms, r, move = 0;
    if (!s->connected) return -1;
    if (s->auth_polling) {
        int d = (int)(s->auth_poll_at - now);
        if (d < wait) wait = d < 0 ? 0 : d;
    }
    if (s->logged_on) {
        int d = (int)(s->hb_at - now);
        if (d < wait) wait = d < 0 ? 0 : d;
    }
    r = ws_recv(&s->ws, wait);
    if (r > 0) move = handle(s, s->ws.msg.data, s->ws.msg.len, 0);
    if (r < 0 || move) {
        if (reconnect(s, r < 0 ? "Connection to Steam lost" : "Steam asked us to move") < 0) {
            if (s->cb.disconnected) s->cb.disconnected(s->u, "Could not reach Steam");
            return -1;
        }
        return 0;
    }
    now = plat_ms();
    if (s->auth_polling && (int)(now - s->auth_poll_at) >= 0) poll_auth(s);
    if (s->logged_on && (int)(now - s->hb_at) >= 0) {
        send_msg(s, EMSG_HEARTBEAT, NULL, 0, NULL);
        s->hb_at = now + s->hb_ms;
    }
    return 0;
}

int steam_send_message(steam_t *s, uint64_t to, const char *text)
{
    buf_t b;
    int r;
    buf_init(&b);
    pb_fixed64(&b, 1, to);
    pb_sint32(&b, 2, 1);   /* chat message */
    pb_string(&b, 3, text);
    pb_varint(&b, 4, 0);   /* no BBCode */
    r = call(s, "FriendMessages.SendMessage#1", &b, JOB_SEND_MSG);
    buf_free(&b);
    return r;
}

int steam_set_state(steam_t *s, int state)
{
    buf_t b;
    int r;
    s->want_online = state;
    if (!s->logged_on) return 0;
    buf_init(&b);
    pb_varint(&b, 1, (uint32_t)state);
    r = send_msg(s, EMSG_CHANGE_STATUS, NULL, 0, &b);
    buf_free(&b);
    return r;
}

void steam_disconnect(steam_t *s)
{
    if (s->logged_on) send_msg(s, EMSG_LOGOFF, NULL, 0, NULL);
    ws_close(&s->ws);
    s->connected = s->logged_on = 0;
    s->auth_active = s->auth_polling = 0;
    free(s->friends);
    s->friends = NULL;
    s->nfriends = 0;
    free(s->library.games);
    memset(&s->library, 0, sizeof s->library);
    memset(&s->profile, 0, sizeof s->profile);
}
