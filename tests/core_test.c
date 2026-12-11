/* core_test pb            protobuf round trip (prints OK)
 * core_test misc          buffer limits, text conversion (prints OK)
 * core_test json          the JSON reader and HTML to text, with broken and hostile input (prints OK)
 * core_test sha1 FILE     prints FILE's SHA-1 in hex
 * core_test gunzip FILE [LIMIT]   with LIMIT: must refuse to unpack more than LIMIT bytes
 * core_test gunzip FILE   unpacks FILE, writes the result to stdout
 */
#include "../src/json.h"
#include "../src/pb.h"
#include "../src/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int test_pb(void)
{
    buf_t b, sub;
    pb_reader_t r;
    int seen = 0;
    buf_init(&b);
    buf_init(&sub);
    pb_varint(&sub, 1, 42);
    pb_varint(&b, 1, 300);
    pb_sint32(&b, 2, -5);
    pb_fixed64(&b, 3, 0x0110000100000000ull);
    pb_string(&b, 4, "Amiga");
    pb_msg(&b, 5, &sub);
    pb_float(&b, 6, 2.5f);
    pb_varint(&b, 108, 7);
    pb_reader_init(&r, b.data, b.len);
    while (pb_next(&r)) {
        switch (r.field) {
        case 1: seen += r.v == 300; break;
        case 2: seen += (int32_t)r.v == -5; break;
        case 3: seen += r.v == 0x0110000100000000ull; break;
        case 4: seen += r.len == 5 && !memcmp(r.data, "Amiga", 5); break;
        case 5: {
            pb_reader_t s;
            pb_reader_init(&s, r.data, r.len);
            seen += pb_next(&s) && s.field == 1 && s.v == 42;
            break;
        }
        case 6: seen += pb_as_float(&r) == 2.5f && pb_float_ms(&r) == 2500; break;
        case 108: seen += r.v == 7; break;
        }
    }
    buf_free(&b);
    buf_free(&sub);
    printf(seen == 7 && !r.err ? "OK\n" : "FAIL %d\n", seen);
    return seen == 7 ? 0 : 1;
}

static int test_misc(void)
{
    buf_t b;
    static const char src[128];
    char out[32];
    int bad = 0;
    buf_init(&b);
    b.limit = 100;
    buf_put(&b, src, 30);
    buf_put(&b, src, 70);
    bad += b.oom || b.len != 100;      /* up to the limit is fine */
    buf_u8(&b, 1);
    bad += !b.oom || b.len != 100;     /* one more is not */
    buf_free(&b);
    buf_put(&b, src, 10);
    buf_put(&b, src, (size_t)-2);      /* len + n would wrap */
    bad += !b.oom || b.len != 10;
    buf_free(&b);
    /* an escape sequence, a C1 control (U+009B, the Amiga's CSI) and a normal accent */
    utf8_to_latin1("a\x1b[1mb\xc2\x9b" "c\xc3\xa9\n", out, sizeof out);
    bad += strcmp(out, "a [1mb c\xe9 ") != 0;
    utf8_to_latin1("Spyro\xe2\x84\xa2 \xe2\x80\xa2 x", out, sizeof out);
    bad += strcmp(out, "SpyroTM \xb7 x") != 0;
    {
        /* Steam's BBCode out of profile text; other brackets stay */
        char t[] = "[b]Hi[/b] [URL=https://x.example/a]site[/url] [not a tag] [list][*]one[/list] [h1]T[/H1] [";
        int y, m, d;
        strip_bbcode(t);
        bad += strcmp(t, "Hi site [not a tag] - one T [") != 0;
        unix_date(0, &y, &m, &d);
        bad += y != 1970 || m != 1 || d != 1;
        unix_date(951782400u, &y, &m, &d); /* a leap day */
        bad += y != 2000 || m != 2 || d != 29;
        unix_date(1700000000u, &y, &m, &d);
        bad += y != 2023 || m != 11 || d != 14;
        unix_date(4294967295u, &y, &m, &d); /* the last second an unsigned 32-bit time can hold */
        bad += y != 2106 || m != 2 || d != 7;
    }
    printf(bad ? "FAIL %d\n" : "OK\n", bad);
    return bad;
}

static int fails;

static void expect(int ok, const char *what)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        fails++;
    }
}

static json_t doc(const char *s) { return json_doc(s, strlen(s)); }

static int test_json(void)
{
    static const char good[] = "{\"a\": 12, \"b\":\"x\\u00e9\\ud83d\\ude00\\\"\\n\", \"c\":[1, 2, {\"d\":true}],"
                               " \"n\":null, \"s\":\"95\", \"neg\":-7, \"e\":\"\\u0000\\ud800z\"}";
    json_t d = doc(good), v, x, k;
    json_iter_t it;
    char out[64];
    int count = 0;
    expect(json_get(d, "a", &v) && json_int(v, -1) == 12, "a number");
    expect(json_get(d, "b", &v) && json_str(v, out, sizeof out) == 9 && !strcmp(out, "x\xc3\xa9\xf0\x9f\x98\x80\"\n"),
           "escapes, a surrogate pair");
    expect(json_get(d, "s", &v) && json_int(v, -1) == 95, "a number in a string");
    expect(json_get(d, "neg", &v) && json_int(v, 0) == -7, "a negative number");
    expect(json_get(d, "e", &v) && json_str(v, out, sizeof out) && !strcmp(out, " \xef\xbf\xbdz"), "NUL and half a pair");
    expect(!json_get(d, "missing", &v), "a missing key");
    expect(!json_get(d, "c\"", &v) && !json_get(d, "", &v), "a key that only starts the same");
    expect(json_get(d, "n", &v) && json_type(v) == 'n' && !json_bool(v), "null");
    if (json_get(d, "c", &v)) {
        json_iter(v, &it);
        while (json_next(&it, NULL, &x)) count++;
        expect(count == 3 && json_get(x, "d", &k) && json_bool(k), "an array, an object in it");
    } else expect(0, "an array");
    /* cut short, never half a character: "hé" is 3 bytes, the buffer holds 4 with the NUL */
    expect(json_get(doc("{\"t\":\"h\xc3\xa9llo\"}"), "t", &v) && json_str(v, out, 4) == 6 && !strcmp(out, "h\xc3\xa9"),
           "a string cut to fit");
    expect(json_get(doc("{\"t\":\"h\xc3\xa9llo\"}"), "t", &v) && json_str(v, out, 3) == 6 && !strcmp(out, "h"),
           "a string cut before a two-byte character");
    /* broken and hostile text: every lookup fails, nothing is read past the end */
    {
        static const char *const bad[] = {"", "{", "{\"a\"", "{\"a\":", "{\"a\":\"abc", "{\"a\":\"abc\\", "{\"a\" 1}",
                                          "[1,2", "{\"a\":1,}", "{\"a\":1 \"b\":2}", "\"\\u12", "{\"a\":[}", "nul",
                                          "{\"x\":{\"y\":[\"]\"]}, \"a\":5"};
        size_t i;
        for (i = 0; i < sizeof bad / sizeof *bad; i++) {
            /* a copy of exactly the bad text, so the sanitizer sees any read past its end */
            size_t n = strlen(bad[i]);
            char *c = malloc(n ? n : 1);
            memcpy(c, bad[i], n);
            d = json_doc(c, n);
            /* what is valid before the break may be found; the point is that nothing reads past the end */
            if (json_get(d, "a", &v)) json_str(v, out, sizeof out);
            json_iter(d, &it);
            while (json_next(&it, &k, &v)) json_str(v, out, sizeof out);
            free(c);
        }
    }
    {
        /* nesting far past the limit; and a number too long for a long */
        size_t n = 200000, i;
        char *deep = malloc(n + 32);
        strcpy(deep, "{\"a\":");
        for (i = 5; i < n; i++) deep[i] = '[';
        strcpy(deep + n, "], \"b\":1}");
        expect(!json_get(json_doc(deep, strlen(deep)), "b", &v), "nesting 200000 deep");
        free(deep);
        expect(json_get(doc("{\"a\":99999999999999999999999}"), "a", &v) && json_int(v, -1) == -1, "a huge number");
        expect(json_get(doc("{\"a\":1e20}"), "a", &v) && json_int(v, -1) == -1, "a number with an exponent");
        expect(json_get(doc("{\"a\":\"Spyro\xe2\x84\xa2 \xff\xc3\"}"), "a", &v) && json_str(v, out, sizeof out) &&
               !strcmp(out, "Spyro\xe2\x84\xa2 ??"), "UTF-8 as it came, broken bytes as '?'");
    }
    {
        char t[] = "<p>Hi &amp; bye<br>x&#233;&#x1F600;</p><ul><li>one</li><li>two</li></ul>&bogus; <b>bold</b>   "
                   "tail\t\r\n\n\n\nend &#0; &#xD800; &trade; <unclosed and more";
        html_to_text(t);
        expect(!strcmp(t, "Hi & bye\nx\xc3\xa9\xf0\x9f\x98\x80\n\n- one\n- two\n&bogus; bold tail\n\nend ? ? (TM)"),
               "HTML to text");
        if (strcmp(t, "Hi & bye\nx\xc3\xa9\xf0\x9f\x98\x80\n\n- one\n- two\n&bogus; bold tail\n\nend ? ? (TM)")) printf("     got: %s\n", t);
    }
    {
        char t[] = "&#99999999999; &#x; &#; &; &#65; <<<<>";
        html_to_text(t);
        expect(!strcmp(t, "&#99999999999; &#x; &#; &; A <<<<>"), "odd entities");
        if (strcmp(t, "&#99999999999; &#x; &#; &; A <<<<>")) printf("     got: %s\n", t);
    }
    if (!fails) puts("OK");
    return fails;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "pb")) return test_pb();
    if (argc > 1 && !strcmp(argv[1], "misc")) return test_misc();
    if (argc > 1 && !strcmp(argv[1], "json")) return test_json();
    if (argc > 2 && !strcmp(argv[1], "sha1")) {
        FILE *f = fopen(argv[2], "rb");
        buf_t in;
        uint8_t t[4096], d[20];
        char hex[41];
        size_t n;
        if (!f) return 1;
        buf_init(&in);
        while ((n = fread(t, 1, sizeof t, f)) > 0) buf_put(&in, t, n);
        fclose(f);
        sha1(in.data ? in.data : t, in.len, d);
        hex_encode(d, 20, hex);
        puts(hex);
        buf_free(&in);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "gunzip")) {
        FILE *f = fopen(argv[2], "rb");
        buf_t in, out;
        uint8_t t[4096];
        size_t n;
        if (!f) return 1;
        buf_init(&in);
        buf_init(&out);
        if (argc > 3) out.limit = (size_t)atol(argv[3]);
        while ((n = fread(t, 1, sizeof t, f)) > 0) buf_put(&in, t, n);
        fclose(f);
        if (gunzip(in.data, in.len, &out)) {
            buf_free(&in);
            buf_free(&out);
            return 2;
        }
        fwrite(out.data, 1, out.len, stdout);
        buf_free(&in);
        buf_free(&out);
        return 0;
    }
    return 1;
}
