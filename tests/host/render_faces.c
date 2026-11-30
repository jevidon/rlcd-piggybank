// Draws the faces with main/faces.c and main/gfx.c into BMP files, for checking layouts without the device.
// The "single-*" files use one source and the same numbers as the 0.1.0 layout checks, so they can be compared
// with drawings made by that firmware. The price-and-battery drawings (0.4.0) go into v040/, with contact
// sheets of them in sheets/. Every drawing is checked: no text leaves the screen, and no text overlaps another
// text, a line, the pig, a QR code or an icon (light text must sit on its dark bar).
// Usage: render_faces OUT_DIR      (built with -DGFX_RECORD for the checks)
#include "faces.h"
#include "gfx.h"
#include "util.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <sys/stat.h>

int host_verbose;
static char s_out[600];
static const char *s_dir;

static void write_bmp(const char *path, const uint8_t *px, int w, int h, bool invert)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    int row = (w * 3 + 3) & ~3, size = 54 + row * h;
    uint8_t hdr[54] = { 'B', 'M' };
    uint32_t v32[] = { (uint32_t)size, 0, 54, 40, (uint32_t)w, (uint32_t)h };   // little-endian header fields from offset 2
    memcpy(hdr + 2, v32, sizeof v32);
    uint16_t v16[] = { 1, 24 };
    memcpy(hdr + 26, v16, sizeof v16);
    fwrite(hdr, 1, 54, f);
    uint8_t *line = calloc(1, row);
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            bool ink = px[(size_t)y * w + x] != 0;
            if (invert) ink = !ink;
            uint8_t *p = line + x * 3;
            if (ink) { p[0] = 0x1C; p[1] = 0x22; p[2] = 0x1D; } else { p[0] = 0xAD; p[1] = 0xBE; p[2] = 0xB7; }
        }
        fwrite(line, 1, row, f);
    }
    free(line);
    fclose(f);
}

void st7305_show(const uint8_t *px, int w, int h, bool flip, bool invert)
{
    write_bmp(s_out, px, w, h, invert);
}

/* ---------- layout checks ---------- */
static int s_checked, s_bad, s_tight;
static bool s_strict;          // the 0.4.0 drawings: text closer than 2 px to anything is a problem too
static FILE *s_manifest;

#ifdef GFX_RECORD
static bool meets(const gfx_item_t *a, const gfx_item_t *b)
{
    return a->x0 <= b->x1 && b->x0 <= a->x1 && a->y0 <= b->y1 && b->y0 <= a->y1;
}
// closer than 2 px (touching counts)
static bool near(const gfx_item_t *a, const gfx_item_t *b)
{
    return a->x0 - 2 <= b->x1 && b->x0 <= a->x1 + 2 && a->y0 - 2 <= b->y1 && b->y0 <= a->y1 + 2;
}
static bool inside(const gfx_item_t *a, const gfx_item_t *b)
{
    return a->x0 >= b->x0 && a->x1 <= b->x1 && a->y0 >= b->y0 && a->y1 <= b->y1;
}
static void problem(const char *name, int *n, const char *fmt, const char *a, const char *b)
{
    if (!(*n)++) s_bad++;
    printf("  LAYOUT %s: ", name);
    printf(fmt, a, b);
    printf("\n");
}
#endif

// Checks the drawing just made, and lists its texts in the manifest.
static void check(const char *name)
{
    s_checked++;
#ifdef GFX_RECORD
    int w = gfx_w(), h = gfx_h(), n = 0;
    if (s_manifest) fprintf(s_manifest, "%s:", name);
    for (int i = 0; i < gfx_nitems; i++) {
        const gfx_item_t *a = &gfx_items[i];
        if (a->kind != GI_TEXT) continue;
        if (s_manifest) fprintf(s_manifest, " [%s]%g", a->s, a->size);
        if (a->x0 < 0 || a->y0 < 0 || a->x1 >= w || a->y1 >= h) problem(name, &n, "'%s' leaves the screen%s", a->s, "");
        bool on_bar = false;
        for (int j = 0; j < gfx_nitems; j++) {
            const gfx_item_t *b = &gfx_items[j];
            if (j == i) continue;
            if (b->kind == GI_TEXT) {
                if (j > i && meets(a, b)) problem(name, &n, "'%s' overlaps '%s'", a->s, b->s);
                else if (j > i && near(a, b)) { s_tight++; if (s_strict) problem(name, &n, "'%s' is closer than 2 px to '%s'", a->s, b->s); }
                continue;
            }
            if (a->c == 0) { if (b->kind == GI_FILL && b->c == 1 && inside(a, b)) on_bar = true; continue; }
            if (b->c == 1 && meets(a, b)) problem(name, &n, "'%s' runs into a %s", a->s, b->kind == GI_SHAPE ? b->s : "line or bar");
            else if (b->c == 1 && near(a, b)) { s_tight++; if (s_strict) problem(name, &n, "'%s' is closer than 2 px to a %s", a->s, b->kind == GI_SHAPE ? b->s : "line or bar"); }
        }
        if (a->c == 0 && !on_bar) problem(name, &n, "light text '%s' is off its dark bar%s", a->s, "");
    }
    if (s_manifest) fprintf(s_manifest, "\n");
#else
    (void)name;
#endif
}

/* ---------- contact sheets: drawings side by side with a caption under each ---------- */
#define CAP_H 20
static struct { uint8_t *px; int cols, rows, cw, ch, n, W, H; char path[600]; } sheet;

static void sheet_begin(const char *name, int cols, int rows, int cw, int chh)
{
    sheet.cols = cols; sheet.rows = rows; sheet.cw = cw + 8; sheet.ch = chh + CAP_H + 8; sheet.n = 0;
    sheet.W = cols * sheet.cw + 8; sheet.H = rows * sheet.ch + 8;
    free(sheet.px);
    sheet.px = calloc((size_t)sheet.W * sheet.H, 1);
    char dir[560];
    snprintf(dir, sizeof dir, "%s/sheets", s_dir);
    mkdir(dir, 0755);
    snprintf(sheet.path, sizeof sheet.path, "%s/%s.bmp", dir, name);
}
// Adds the drawing just made (still in the drawing buffer) with a caption.
static void sheet_add(const char *caption)
{
    if (!sheet.px || sheet.n >= sheet.cols * sheet.rows) return;
    int w = gfx_w(), h = gfx_h(), cx = 8 + (sheet.n % sheet.cols) * sheet.cw, cy = 8 + (sheet.n / sheet.cols) * sheet.ch;
    const uint8_t *px = gfx_pixels();
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) sheet.px[(size_t)(cy + y) * sheet.W + cx + x] = px[y * w + x] ? 1 : 2;   // 2: paper
    gfx_begin(w, CAP_H);
    gfx_text(caption, 2, 14, 13, FONT_SEMI, AL_LEFT, 0.5f, 1);
    px = gfx_pixels();
    for (int y = 0; y < CAP_H; y++)
        for (int x = 0; x < w; x++) if (px[y * w + x]) sheet.px[(size_t)(cy + h + 2 + y) * sheet.W + cx + x] = 1;
    sheet.n++;
}
static void sheet_end(void)
{
    if (!sheet.px) return;
    // white page, panel colours inside each drawing
    FILE *f = fopen(sheet.path, "wb");
    if (f) {
        int row = (sheet.W * 3 + 3) & ~3, size = 54 + row * sheet.H;
        uint8_t hdr[54] = { 'B', 'M' };
        uint32_t v32[] = { (uint32_t)size, 0, 54, 40, (uint32_t)sheet.W, (uint32_t)sheet.H };
        memcpy(hdr + 2, v32, sizeof v32);
        uint16_t v16[] = { 1, 24 };
        memcpy(hdr + 26, v16, sizeof v16);
        fwrite(hdr, 1, 54, f);
        uint8_t *line = calloc(1, row);
        for (int y = sheet.H - 1; y >= 0; y--) {
            for (int x = 0; x < sheet.W; x++) {
                uint8_t v = sheet.px[(size_t)y * sheet.W + x], *p = line + x * 3;
                if (v == 1) { p[0] = 0x1C; p[1] = 0x22; p[2] = 0x1D; }
                else if (v == 2) { p[0] = 0xAD; p[1] = 0xBE; p[2] = 0xB7; }
                else { p[0] = p[1] = p[2] = 0xFF; }
            }
            fwrite(line, 1, row, f);
        }
        free(line);
        fclose(f);
    }
    free(sheet.px);
    sheet.px = NULL;
}

static config_t C;
static app_state_t S;
static net_info_t N;

// Public test vectors only (BIP84 "abandon ... about" wallet, ELIP-150 vector 6) and a made-up address. The wallet
// names and amounts are samples. None of them is a real wallet.
#define BIP84 "wpkh([73c5da0a/84h/0h/0h]xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V/<0;1>/*)#qf45pmyh"
#define SAMPLE_ADDR "bc1qexamp7eaddressf0rpr0t0typeqqqqqqqqqqqq"
#define LQ "ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),elwpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/<0;1>/*))"
// ELIP-150 vector 6's confidential address: the length of a real one (a public test vector, not payable by anyone's wallet here)
#define LQ_ADDR "lq1qqdx5wnttttzulcs6ujlg9pfts6mp3r4sdwg5ekdej566n5wxzk88vknpl78t02k2xqgdh9ltmfmpy9ssk7qfvr33xa22hpw23"

static src_state_t *add(const char *kind, const char *label, const char *text, int64_t conf, int64_t pend, int cc, int cp, src_status_t st)
{
    int k = C.nsources;
    source_cfg_t *s = &C.sources[C.nsources++];
    memset(s, 0, sizeof *s);
    s->id = C.next_source_id++;
    strcpy(s->kind, kind);
    strcpy(s->label, label);
    strcpy(s->text, text);
    strcpy(s->script_type, "wpkh");
    src_state_t *r = &S.src[k];
    memset(r, 0, sizeof *r);
    r->id = s->id;
    r->key = source_key(s);
    r->kind = source_kind_from_id(kind);
    r->status = st;
    r->have_data = st == SS_OK || st == SS_STALE;
    r->last_good = 1795000000 - (st == SS_STALE ? 7200 : 0);
    r->confirmed = conf; r->pending = pend; r->coins_confirmed = cc; r->coins_pending = cp;
    r->next_idx = -1;
    if (st == SS_UNSUPPORTED) strcpy(r->error, LIQUID_NEEDS_NODE);
    if (r->kind == SRC_BTC_ADDR && st != SS_INVALID) strcpy(r->next_addr, text);
    return r;
}

// The numbers the 0.1.0 layout checks used, as one source.
static void base(void)
{
    memset(&C, 0, sizeof C);
    C.next_source_id = 1;
    C.include_unconfirmed = true;
    C.goal_enabled = true; C.goal_sats = 5000000; strcpy(C.goal_label, "Stack to 5M");
    strcpy(C.fiat, "NZD"); strcpy(C.unit, "NZD"); strcpy(C.face, "balance");
    C.show_header = C.show_footer = true;
    strcpy(C.clock, "24"); strcpy(C.power, "usb"); strcpy(C.name, "Piggybank");
    memset(&S, 0, sizeof S);
    S.status = ST_OK; S.wallet_ok = true; S.have_data = true;
    S.tip = 976412; S.price = 170000; strcpy(S.price_cur, "NZD"); S.fee = 4;
    S.last_sync = 1795000000;
    src_state_t *r = add("btc-desc", "Savings", BIP84, 2797113, 50000, 6, 1, SS_OK);
    r->checked = 49; r->used = 8; r->next_idx = 8; strcpy(r->next_addr, SAMPLE_ADDR);
    memset(&N, 0, sizeof N);
    N.connected = true; N.rssi = -58; strcpy(N.hostname, "piggybank");
}

// Two: the descriptor above and a single address.
static void two(void)
{
    base();
    add("btc-addr", "Spending", "bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu", 1250000, 0, 3, 0, SS_OK);
}

// Six, with one stale and one Liquid.
static void six(void)
{
    base();
    add("btc-addr", "Spending", "bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu", 1250000, 0, 3, 0, SS_OK);
    add("btc-addr", "Taproot coins", "bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr", 480000, 0, 2, 0, SS_STALE);
    add("liquid", "Liquid", "ct(slip77(00),elwpkh(xpub))", 0, 0, 0, 0, SS_UNSUPPORTED);
    add("btc-addr", "Kids' savings jar for later", "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA", 125000, 0, 1, 0, SS_OK);
    add("btc-desc", "Old wallet", BIP84, 64000, 0, 1, 0, SS_OK);
}

// A screen laid out like the one described for 0.4.0, with made-up sample numbers: 12,345 sats, US$80,000 =
// NZ$140,000, 1,250 sats per US dollar, battery 82%, amounts in NZD. All the 0.4.0 settings at their defaults.
static void sample(void)
{
    base();
    C.nsources = 0; C.next_source_id = 1; memset(&S.src, 0, sizeof S.src);
    C.goal_sats = 100000; strcpy(C.goal_label, "Stack to 100K");
    strcpy(C.power, "battery");
    strcpy(C.price_show, "off"); strcpy(C.price_in, "usd"); strcpy(C.price_where, "footer"); strcpy(C.battery, "icon");
    S.tip = 900000; S.price = 140000; strcpy(S.price_cur, "NZD"); S.price_usd = 80000;
    S.last_sync = 1794960000 + 10 * 3600 + 57 * 60;      // 10:57
    src_state_t *r = add("btc-desc", "Family savings", BIP84, 12345, 0, 2, 0, SS_OK);
    r->checked = 44; r->used = 2; r->next_idx = 2; strcpy(r->next_addr, SAMPLE_ADDR);
    N.rssi = -60;
}

static void shot(const char *name)
{
    snprintf(s_out, sizeof s_out, "%s/%s.bmp", s_dir, name);
    faces_render(&C, &S, &N, 82);
    check(name);
}
// (the panel has been landscape only since 0.4.2; the name keeps its "-landscape" so drawings compare with older ones)
static void both(const char *name)
{
    char n[80];
    snprintf(n, sizeof n, "%s-landscape", name); shot(n);
}

/* ---------- 0.4.0: the price and the battery level ---------- */
static const char *WHERE[] = { "footer", "line", "strip", "header" };
static const char *WHERE_WORDS[] = { "BOTTOM BAR", "LINE", "STRIP", "TOP BAR" };
static const char *SHOW[] = { "price", "sats", "both" };
static const char *IN[] = { "usd", "same" };
static const char *BAT[] = { "off", "icon", "percent" };

// one drawing of the matrix, into v040/ and the open sheet
static void v040(const char *name, const char *caption)
{
    char dir[560];
    snprintf(dir, sizeof dir, "%s/v040", s_dir);
    mkdir(dir, 0755);
    const char *d = s_dir;
    s_dir = dir;
    shot(name);
    s_dir = d;
    sheet_add(caption);
}
static void set_price(const char *show, const char *in, const char *where, const char *bat)
{
    strcpy(C.price_show, show); strcpy(C.price_in, in); strcpy(C.price_where, where); strcpy(C.battery, bat);
}
// a price in US dollars, with NZD at the sample's rate
static void at_price(double usd)
{
    S.price_usd = usd;
    S.price = usd * (140000.0 / 80000.0);
}

// 0.5.0: what the bottom bar says while the device sleeps between refreshes on battery.
static void sleep_notices(void)
{
    const char *N[] = { "DASHBOARD OPEN UNTIL 10:57  PIGGYBANK.LOCAL", "DASHBOARD OPEN UNTIL 10:57 PM  KITCHEN-PIGGYBANK-2.LOCAL",
                        "BATTERY LOW: NOT UPDATING", "BATTERY EMPTY: CHARGE IT, THEN PRESS KEY" };
    const char *F[] = { "balance", "goal", "deposit", "stats", "price" };
    char name[160], cap[160];
    sheet_begin("sleep-notices", 5, 4, 400, 300);
    for (int i = 0; i < 4; i++)
        for (int f = 0; f < 5; f++) {
            sample(); strcpy(C.face, F[f]); strcpy(C.battery, "percent");
            if (i >= 2) S.status = ST_OK;
            faces_notice(N[i]);
            snprintf(name, sizeof name, "sleep-notice-%d-%s", i, F[f]);
            snprintf(cap, sizeof cap, "%s / %.40s", F[f], N[i]); str_upper(cap);
            v040(name, cap);
        }
    faces_notice(NULL);
    sheet_end();
}

// 0.5.2: after a start, the panel goes through "trying" states before saying anything failed: connecting to
// Wi-Fi, then refreshing, with the remembered numbers kept; only then UPDATED, or the failure. A sheet of the
// Balance and Price faces in each state, and the screens of a cold start (nothing remembered).
static void one(const char *name, const char *caption)
{
    char dir[560];
    snprintf(dir, sizeof dir, "%s/v052", s_dir);
    mkdir(dir, 0755);
    const char *d = s_dir;
    s_dir = dir;
    shot(name);
    s_dir = d;
    sheet_add(caption);
}
static void starting_states(void)
{
    struct { const char *tag, *words; sync_status_t st; bool wifi; src_status_t src; uint8_t why; } D[] = {
        { "connecting", "CONNECTING (WI-FI STILL JOINING)", ST_CONNECTING, false, SS_OK, WHY_NONE },
        { "refreshing", "REFRESHING (WI-FI UP, WALLETS BEING CHECKED)", ST_REFRESHING, true, SS_SYNCING, WHY_NONE },
        { "updated", "UPDATED (EVERY WALLET CHECKED)", ST_OK, true, SS_OK, WHY_NONE },
        { "no-wifi", "WI-FI FAILED (20 S, OR THE SETUP NETWORK)", ST_OFFLINE, false, SS_OK, WHY_NONE },
        { "node-failed", "THE SERVER FAILED", ST_OFFLINE, true, SS_STALE, WHY_SERVER },
        { "not-updated", "A SLEEP CUT IT SHORT (ALSO STORED)", ST_PARTIAL, true, SS_STALE, WHY_NONE },
    };
    const char *F[] = { "balance", "price" };
    char name[160], cap[160];
    sheet_begin("starting", 2, 9, 400, 300);
    for (size_t i = 0; i < sizeof D / sizeof D[0]; i++)
        for (int f = 0; f < 2; f++) {
            sample(); strcpy(C.face, F[f]); strcpy(C.price_show, "price"); strcpy(C.battery, "percent");
            S.status = D[i].st; N.connected = D[i].wifi;
            S.src[0].status = D[i].src; S.src[0].why = D[i].why;
            if (D[i].src == SS_STALE) strcpy(S.src[0].error, D[i].why ? "Could not connect to the server" : "Not checked before the device went back to sleep");
            snprintf(name, sizeof name, "start-%s-%s", D[i].tag, F[f]);
            snprintf(cap, sizeof cap, "%s / %s", F[f], D[i].words); str_upper(cap);
            one(name, cap);
        }
    // a cold start: nothing remembered
    struct { const char *tag, *words; sync_status_t st; bool wifi; int prog; src_status_t src; } K[] = {
        { "connecting", "COLD START / CONNECTING", ST_CONNECTING, false, 0, SS_WAITING },
        { "checking", "COLD START / CHECKING (NODE SCAN)", ST_REFRESHING, true, 0, SS_SYNCING },
        { "checking-addresses", "COLD START / CHECKING ADDRESSES", ST_SYNCING, true, 12, SS_SYNCING },
        { "no-wifi", "COLD START / WI-FI FAILED", ST_OFFLINE, false, 0, SS_WAITING },
        { "node-failed", "COLD START / THE SERVER FAILED", ST_OFFLINE, true, 0, SS_FAILED },
    };
    for (size_t i = 0; i < sizeof K / sizeof K[0]; i++) {
        sample(); strcpy(C.price_show, "price"); strcpy(C.battery, "percent");
        S.have_data = false; S.last_sync = 0; S.src[0].have_data = false; S.src[0].last_good = 0;
        S.status = K[i].st; N.connected = K[i].wifi;
        S.src[0].status = K[i].src;
        if (K[i].src == SS_FAILED) { S.src[0].why = WHY_SERVER; strcpy(S.src[0].error, "Could not connect to the server"); }
        if (K[i].prog) { S.progress = K[i].prog; S.progress_of = 44; S.syncing_id = S.src[0].id; }
        snprintf(name, sizeof name, "start-cold-%s", K[i].tag);
        one(name, K[i].words);
    }
    sheet_end();
}

// 0.4.1: the Balance face is the Price face turned round. Each case drawn on both, side by side.
static void balance_and_price(void)
{
    struct { const char *tag, *words; } P[] = {
        { "nzd-usd", "NZD AMOUNTS / PRICE IN USD" }, { "nzd-same", "NZD AMOUNTS / PRICE IN NZD" }, { "usd", "USD AMOUNTS" },
        { "sats-nzd", "SATS, FIAT NZD" }, { "sats-off", "SATS, FIAT OFF" }, { "btc-usd", "BTC, FIAT USD" },
        { "btc-eur-same", "BTC, FIAT EUR / PRICE IN EUR" }, { "privacy", "PRIVACY" }, { "unconfirmed", "UNCONFIRMED" },
        { "noprice", "NO PRICE YET" }, { "longname", "LONG WALLET NAME" }, { "battery", "BATTERY PERCENT" },
        { "wallets", "SIX WALLETS, ONE NOT UPDATED" }, { "liquid-incomplete", "LIQUID INCOMPLETE" }, { "big-fiat", "SEVEN-FIGURE NZD BALANCE" },
        { "price-1250000", "PRICE US$1,250,000" }, { "sats-9", "123,456,789 SATS" }, { "privacy-sats", "PRIVACY, SATS, UNCONFIRMED" },
    };
    const char *pair[] = { "balance", "price" };
    int np = sizeof P / sizeof P[0];
    char name[160], cap[160];
    {
        for (int k = 0; k < np; k++) {
            if (k % 6 == 0) {
                snprintf(name, sizeof name, "pairs-%d-%s", k / 6 + 1, "landscape");
                sheet_begin(name, 4, 3, 400, 300);
            }
            for (int f = 0; f < 2; f++) {
                src_state_t *q;
                if (k == 12) { six(); S.status = ST_PARTIAL; strcpy(C.power, "battery"); at_price(80000); }
                else if (k == 13) {
                    two(); q = add("liquid", "Liquid", LQ, 2713000, 0, 6, 0, SS_OK);
                    q->status = SS_INCOMPLETE; S.status = ST_PARTIAL; strcpy(C.power, "battery"); at_price(80000);
                } else sample();
                switch (k) {
                case 1: strcpy(C.price_in, "same"); break;
                case 2: strcpy(C.fiat, "USD"); strcpy(C.unit, "USD"); S.price = 80000; strcpy(S.price_cur, "USD"); break;
                case 3: strcpy(C.unit, "sats"); break;
                case 4: strcpy(C.fiat, "off"); strcpy(C.unit, "sats"); S.price = 0; S.price_cur[0] = 0; break;
                case 5: strcpy(C.fiat, "USD"); strcpy(C.unit, "btc"); S.price = 80000; strcpy(S.price_cur, "USD"); break;
                case 6: strcpy(C.fiat, "EUR"); strcpy(C.unit, "btc"); S.price = 55220; strcpy(S.price_cur, "EUR"); strcpy(C.price_in, "same"); break;
                case 7: C.privacy = true; break;
                case 8: S.src[0].pending = 5000; S.src[0].coins_pending = 1; break;
                case 9: S.price = 0; S.price_usd = 0; break;
                case 10: strcpy(C.sources[0].label, "Kids' savings jar for later"); S.src[0].key = source_key(&C.sources[0]); break;
                case 11: strcpy(C.battery, "percent"); break;
                case 14: S.src[0].confirmed = 1132111957; break;          // NZ$1,234,567.89 at the sample price
                case 15: at_price(1250000); break;
                case 16: strcpy(C.unit, "sats"); S.src[0].confirmed = 123456789; break;
                case 17: C.privacy = true; strcpy(C.unit, "sats"); S.src[0].pending = 5000; S.src[0].coins_pending = 1; break;
                }
                strcpy(C.face, pair[f]);
                snprintf(name, sizeof name, "pair-%s-%s-%s", P[k].tag, pair[f], "landscape");
                snprintf(cap, sizeof cap, "%s / %s", pair[f], P[k].words); str_upper(cap);
                v040(name, cap);
            }
            if (k % 6 == 5 || k == np - 1) sheet_end();
        }
    }
}

static void price_and_battery(void)
{
    char dir[560], name[160], cap[160];
    snprintf(dir, sizeof dir, "%s/manifest.txt", s_dir);
    s_manifest = fopen(dir, "w");
    // the placements are not drawn on the Balance and Price faces (0.4.1), which show the price themselves
    const char *faces[] = { "goal", "stats" };

    // every placement x what x currency x battery on the Savings goal face, landscape:
    // one sheet per placement (rows: what; columns: currency x battery)
    for (int f = 0; f < 1; f++)
        for (int w = 0; w < 4; w++) {
                        snprintf(name, sizeof name, "%s-%s-%s", faces[f], WHERE[w], "landscape");
                sheet_begin(name, 6, 3, 400, 300);
                for (int sh = 0; sh < 3; sh++)
                    for (int in = 0; in < 2; in++)
                        for (int b = 0; b < 3; b++) {
                            sample(); strcpy(C.face, faces[f]);
                            set_price(SHOW[sh], IN[in], WHERE[w], BAT[b]);
                            snprintf(name, sizeof name, "%s-%s-%s-%s-%s-bat-%s", faces[f], "landscape", WHERE[w], SHOW[sh], IN[in], BAT[b]);
                            snprintf(cap, sizeof cap, "%s / %s / %s / BATTERY %s", WHERE_WORDS[w], SHOW[sh], IN[in], BAT[b]);
                            str_upper(cap);
                            v040(name, cap);
                        }
                sheet_end();
            }

    // the Price face: currency x battery x privacy, landscape; then without a price, fiat off, euros, several wallets
    {
        snprintf(name, sizeof name, "price-face-%s", "landscape");
        sheet_begin(name, 6, 3, 400, 300);
        for (int pv = 0; pv < 2; pv++)
            for (int in = 0; in < 2; in++)
                for (int b = 0; b < 3; b++) {
                    sample(); strcpy(C.face, "price"); C.privacy = pv;
                    set_price("off", IN[in], "footer", BAT[b]);
                    snprintf(name, sizeof name, "price-face-%s-%s-bat-%s%s", "landscape", IN[in], BAT[b], pv ? "-privacy" : "");
                    snprintf(cap, sizeof cap, "PRICE FACE / %s / BATTERY %s%s", IN[in], BAT[b], pv ? " / PRIVACY" : "");
                    str_upper(cap);
                    v040(name, cap);
                }
        sample(); strcpy(C.face, "price"); S.price_usd = 0;
        snprintf(name, sizeof name, "price-face-%s-noprice", "landscape"); v040(name, "PRICE FACE / NO PRICE YET");
        sample(); strcpy(C.face, "price"); strcpy(C.fiat, "off"); strcpy(C.unit, "sats"); S.price = 0; S.price_cur[0] = 0;
        snprintf(name, sizeof name, "price-face-%s-fiat-off", "landscape"); v040(name, "PRICE FACE / FIAT OFF, SATS");
        sample(); strcpy(C.face, "price"); strcpy(C.fiat, "EUR"); strcpy(C.unit, "sats");
        S.price = 55220; strcpy(S.price_cur, "EUR"); strcpy(C.price_in, "same");
        snprintf(name, sizeof name, "price-face-%s-eur-same", "landscape"); v040(name, "PRICE FACE / EUR, SAME");
        two(); strcpy(C.face, "price"); S.price_usd = 80000; S.price = 140000; strcpy(C.power, "battery"); strcpy(C.battery, "percent");
        snprintf(name, sizeof name, "price-face-%s-two-wallets", "landscape"); v040(name, "PRICE FACE / TWO WALLETS, NZD");
        sample(); strcpy(C.face, "price"); strcpy(C.price_in, "same"); C.goal_enabled = false;
        strcpy(C.fiat, "USD"); strcpy(C.unit, "USD"); S.price = 80000; strcpy(S.price_cur, "USD");
        snprintf(name, sizeof name, "price-face-%s-usd-same", "landscape"); v040(name, "PRICE FACE / USD AMOUNTS");
        sample(); strcpy(C.face, "price"); at_price(1250000);
        snprintf(name, sizeof name, "price-face-%s-1250000", "landscape"); v040(name, "PRICE FACE / US$1,250,000");
        sheet_end();
    }

    // extremes: seven-figure and four-figure prices (2- and 5-digit sats per dollar), a long wallet name, the
    // 12-hour clock, several wallets; "both" with the battery percentage, the widest case, at every placement
    struct { const char *tag, *words; double usd; int kind; } X[] = {
        { "1250000", "US$1,250,000 / 80 SATS", 1250000, 0 },
        { "5000", "US$5,000 / 20,000 SATS", 5000, 0 },
        { "99960", "US$99,960 / 1,000 SATS", 99960, 0 },
        { "longname", "LONG WALLET NAME", 80000, 1 },
        { "12h", "12-HOUR CLOCK", 1250000, 2 },
        { "wallets", "SIX WALLETS", 80000, 3 },
    };
    int nx = sizeof X / sizeof X[0];
    {
        for (int f = 0; f < 2; f++) {
            snprintf(name, sizeof name, "extremes-%s-%s", faces[f], "landscape");
            sheet_begin(name, 8, nx, 400, 300);
            for (int x = 0; x < nx; x++)
                for (int w = 0; w < 4; w++)
                    for (int in = 0; in < 2; in++) {
                        if (X[x].kind == 3) { six(); strcpy(C.power, "battery"); S.price_usd = 80000; S.tip = 900000; }
                        else sample();
                        strcpy(C.face, faces[f]);
                        set_price("both", IN[in], WHERE[w], "percent");
                        if (X[x].kind != 3) at_price(X[x].usd);
                        if (X[x].kind == 1) { strcpy(C.sources[0].label, "Kids' savings jar for later"); S.src[0].key = source_key(&C.sources[0]); }
                        if (X[x].kind == 2) { strcpy(C.clock, "12"); S.last_sync += 2 * 3600; }   // 12:57 PM
                        snprintf(name, sizeof name, "extreme-%s-%s-%s-%s-%s", X[x].tag, faces[f], "landscape", WHERE[w], IN[in]);
                        snprintf(cap, sizeof cap, "%s / %s / %s", X[x].words, WHERE_WORDS[w], IN[in]);
                        str_upper(cap);
                        v040(name, cap);
                    }
            sheet_end();
        }
    }

    // the other faces with each placement; the bottom bar's status message; bars switched off; other currencies;
    // privacy; amounts in BTC
    {
        snprintf(name, sizeof name, "other-%s", "landscape");
        sheet_begin(name, 8, 6, 400, 300);
        const char *others[] = { "deposit", "stats" };
        for (int f = 0; f < 2; f++)
            for (int w = 0; w < 4; w++) {
                sample(); strcpy(C.face, others[f]); set_price("both", "usd", WHERE[w], "percent");
                snprintf(name, sizeof name, "%s-%s-%s-both-usd-bat-percent", others[f], "landscape", WHERE[w]);
                snprintf(cap, sizeof cap, "%s / %s / BOTH", others[f], WHERE_WORDS[w]); str_upper(cap);
                v040(name, cap);
            }
        for (int w = 0; w < 4; w++) {
            two(); src_state_t *q = add("liquid", "Liquid", LQ, 2713000, 0, 6, 0, SS_STALE);
            q->why = WHY_LQ_SYNCING; q->sync_permille = 68; q->sync_block = 280781; S.status = ST_WAITING;
            strcpy(C.power, "battery"); S.price_usd = 80000; set_price("both", "usd", WHERE[w], "percent");
            snprintf(name, sizeof name, "status-waiting-%s-%s", "landscape", WHERE[w]);
            snprintf(cap, sizeof cap, "LIQUID SYNCING / %s", WHERE_WORDS[w]);
            v040(name, cap);
        }
        for (int w = 0; w < 4; w++) {
            six(); S.status = ST_PARTIAL; strcpy(C.power, "battery"); S.price_usd = 80000;
            set_price("price", "usd", WHERE[w], "icon");
            snprintf(name, sizeof name, "status-partial-%s-%s", "landscape", WHERE[w]);
            snprintf(cap, sizeof cap, "ONE NOT UPDATED / %s", WHERE_WORDS[w]);
            v040(name, cap);
        }
        // a bar switched off: the price placed in it is not shown
        sample(); set_price("both", "usd", "header", "percent"); C.show_header = false;
        snprintf(name, sizeof name, "noheader-%s-header", "landscape"); v040(name, "TOP BAR OFF / TOP BAR");
        sample(); set_price("both", "usd", "footer", "percent"); C.show_footer = false;
        snprintf(name, sizeof name, "nofooter-%s-footer", "landscape"); v040(name, "BOTTOM BAR OFF / BOTTOM BAR");
        sample(); set_price("both", "usd", "strip", "percent"); C.show_footer = false;
        snprintf(name, sizeof name, "nofooter-%s-strip", "landscape"); v040(name, "BOTTOM BAR OFF / STRIP");
        // currencies: fiat off (US dollars), euros, yen, Swiss francs ("same"), US dollar amounts; power on USB
        struct { const char *fiat, *unit, *in; double price; const char *words; } K[] = {
            { "off", "sats", "same", 0, "FIAT OFF, SATS / SAME" },
            { "EUR", "sats", "same", 55220, "EUR, SATS / SAME" },
            { "EUR", "btc", "usd", 55220, "EUR, BTC / USD" },
            { "JPY", "sats", "same", 9243080, "JPY, SATS / SAME" },
            { "CHF", "sats", "same", 52818, "CHF, SATS / SAME" },
            { "USD", "USD", "usd", 80000, "USD AMOUNTS / USD" },
            { "NZD", "NZD", "same", 140000, "NZD AMOUNTS / SAME" },
        };
        for (int k = 0; k < 7; k++)
            for (int w = 0; w < 4; w += 1) {
                if (w == 2 && k > 2) continue;       // the strip with three currencies is enough
                sample(); strcpy(C.fiat, K[k].fiat); strcpy(C.unit, K[k].unit);
                S.price = K[k].price; strcpy(S.price_cur, K[k].price ? K[k].fiat : "");
                set_price("both", K[k].in, WHERE[w], "percent");
                snprintf(name, sizeof name, "currency-%s-%s-%s-%s-%s", K[k].fiat, K[k].unit, K[k].in, "landscape", WHERE[w]);
                snprintf(cap, sizeof cap, "%s / %s", K[k].words, WHERE_WORDS[w]);
                v040(name, cap);
            }
        sheet_end();
        snprintf(name, sizeof name, "privacy-usb-%s", "landscape");
        sheet_begin(name, 8, 2, 400, 300);
        for (int f = 0; f < 2; f++)
            for (int w = 0; w < 4; w++) {
                sample(); strcpy(C.face, faces[f]); C.privacy = true; set_price("both", "usd", WHERE[w], "percent");
                snprintf(name, sizeof name, "privacy-%s-%s-%s", faces[f], "landscape", WHERE[w]);
                snprintf(cap, sizeof cap, "PRIVACY / %s / %s", faces[f], WHERE_WORDS[w]); str_upper(cap);
                v040(name, cap);
                sample(); strcpy(C.face, faces[f]); strcpy(C.power, "usb"); set_price("both", "usd", WHERE[w], "percent");
                snprintf(name, sizeof name, "usb-%s-%s-%s", faces[f], "landscape", WHERE[w]);
                snprintf(cap, sizeof cap, "USB POWER / %s / %s", faces[f], WHERE_WORDS[w]); str_upper(cap);
                v040(name, cap);
            }
        sheet_end();
        // the owner's screen as it is today (every new setting at its default), for comparison
        snprintf(name, sizeof name, "today-%s", "landscape");
        sheet_begin(name, 5, 1, 400, 300);
        const char *all[] = { "balance", "goal", "deposit", "stats", "price" };
        for (int f = 0; f < 5; f++) {
            sample(); strcpy(C.face, all[f]);
            snprintf(name, sizeof name, "today-%s-%s", all[f], "landscape");
            snprintf(cap, sizeof cap, "DEFAULTS / %s", all[f]); str_upper(cap);
            v040(name, cap);
        }
        sheet_end();
    }
}

int main(int argc, char **argv)
{
    char dir[512];
    s_dir = argc > 1 ? argv[1] : ".";
    setenv("TZ", "UTC0", 1); tzset();
    gfx_init();

    // one source, same scenarios and names as the 0.1.0 checks (in single/)
    snprintf(dir, sizeof dir, "%s/single", s_dir);
    mkdir(dir, 0755);
    const char *keep = s_dir;
    s_dir = dir;
    const char *faces[] = { "balance", "goal", "deposit", "stats" };
    for (int i = 0; i < 4; i++) { base(); strcpy(C.face, faces[i]); char n[40]; snprintf(n, sizeof n, "nzd-%s", faces[i]); shot(n); }
    for (int i = 0; i < 4; i++) { base(); strcpy(C.face, faces[i]); C.privacy = true; char n[40]; snprintf(n, sizeof n, "nzd-priv-%s", faces[i]); shot(n); }
    base(); strcpy(C.fiat, "USD"); strcpy(C.unit, "USD"); S.price = 100000; strcpy(S.price_cur, "USD"); shot("usd-balance");
    base(); strcpy(C.fiat, "USD"); strcpy(C.unit, "USD"); S.price = 100000; strcpy(S.price_cur, "USD"); strcpy(C.face, "stats"); shot("usd-stats");
    base(); S.price = 0; shot("nzd-noprice-balance");
    base(); S.price = 100000; strcpy(S.price_cur, "USD"); shot("nzd-stale-usd-price-balance");
    base(); strcpy(C.unit, "sats"); shot("sats-fiat-nzd-balance");
    base(); strcpy(C.unit, "sats"); strcpy(C.face, "stats"); shot("sats-fiat-nzd-stats");
    base(); strcpy(C.unit, "btc"); strcpy(C.fiat, "USD"); S.price = 100000; strcpy(S.price_cur, "USD"); shot("btc-fiat-usd-balance");
    s_dir = keep;

    // stats face with 1, 2 and 6 sources, landscape
    base(); strcpy(C.face, "stats"); both("stats-1");
    two(); strcpy(C.face, "stats"); both("stats-2");
    six(); strcpy(C.face, "stats"); both("stats-6");
    two(); strcpy(C.face, "stats"); strcpy(C.unit, "sats"); strcpy(C.fiat, "off"); both("stats-2-sats-nofiat");
    six(); strcpy(C.face, "stats"); strcpy(C.unit, "btc"); strcpy(C.fiat, "USD"); S.price = 100000; strcpy(S.price_cur, "USD"); both("stats-6-btc");
    six(); strcpy(C.face, "stats"); C.privacy = true; both("stats-6-privacy");
    // deposit face
    base(); strcpy(C.face, "deposit"); both("deposit-1");
    two(); strcpy(C.face, "deposit"); both("deposit-2");
    memset(&C, 0, sizeof C); base(); C.nsources = 0; C.next_source_id = 1; memset(&S.src, 0, sizeof S.src);
    add("btc-addr", "Tip jar", "bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr", 300000, 0, 1, 0, SS_OK);
    strcpy(C.face, "deposit"); both("deposit-single-address");
    memset(&C, 0, sizeof C); base(); C.nsources = 0; C.next_source_id = 1; memset(&S.src, 0, sizeof S.src);
    add("liquid", "Liquid", "ct(slip77(00),elwpkh(xpub))", 0, 0, 0, 0, SS_UNSUPPORTED);
    add("btc-addr", "Spending", "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA", 1250000, 0, 3, 0, SS_OK);
    strcpy(C.face, "deposit"); both("deposit-liquid-first");
    // balance and goal over several sources: the total, with the device name on top
    two(); both("balance-2");
    two(); strcpy(C.face, "goal"); both("goal-2");
    // Liquid: the deposit face with a confidential address (about 100 characters), and an incomplete result
    memset(&C, 0, sizeof C); base(); C.nsources = 0; C.next_source_id = 1; memset(&S.src, 0, sizeof S.src);
    src_state_t *lr = add("liquid", "Liquid", LQ, 2713000, 0, 6, 0, SS_OK);
    strcpy(lr->next_addr, LQ_ADDR); lr->next_idx = 1501;
    strcpy(C.face, "deposit"); both("deposit-liquid-only");
    two(); lr = add("liquid", "Liquid", LQ, 2713000, 0, 6, 0, SS_OK);
    strcpy(lr->next_addr, LQ_ADDR); lr->next_idx = 1501;
    S.src[0].next_addr[0] = S.src[1].next_addr[0] = 0;    // the Bitcoin sources have no address to show: Liquid's is used
    strcpy(C.face, "deposit"); both("deposit-liquid-multi");
    two(); lr = add("liquid", "Liquid", LQ, 2713000, 0, 6, 0, SS_OK);
    lr->status = SS_INCOMPLETE; strcpy(lr->error, "1 coin not counted: the Liquid node no longer has its block (it is pruned).");
    S.status = ST_PARTIAL; strcpy(C.face, "stats"); both("stats-liquid-incomplete");
    two(); lr = add("liquid", "Liquid", LQ, 2713000, 0, 6, 0, SS_OK);
    lr->status = SS_INCOMPLETE; S.status = ST_PARTIAL; both("balance-liquid-incomplete");
    // what the panel says when there is no balance to show yet, or when a node is the problem (0.3.1)
    {
        struct { const char *name; uint8_t why; src_status_t st; sync_status_t overall; int pm, blk; } M[] = {
            { "msg-liquid-syncing", WHY_LQ_SYNCING, SS_FAILED, ST_WAITING, 68, 280781 },
            { "msg-liquid-syncing-noprogress", WHY_LQ_SYNCING, SS_FAILED, ST_WAITING, -1, 280781 },
            { "msg-liquid-starting", WHY_LQ_STARTING, SS_FAILED, ST_WAITING, -1, -1 },
            { "msg-liquid-busy", WHY_LQ_BUSY, SS_FAILED, ST_WAITING, -1, -1 },
            { "msg-liquid-unreachable", WHY_LQ_UNREACHABLE, SS_FAILED, ST_OFFLINE, -1, -1 },
            { "msg-liquid-login", WHY_LQ_LOGIN, SS_FAILED, ST_OFFLINE, -1, -1 },
            { "msg-liquid-denied", WHY_LQ_DENIED, SS_FAILED, ST_OFFLINE, -1, -1 },
            { "msg-liquid-chain", WHY_LQ_CHAIN, SS_FAILED, ST_OFFLINE, -1, -1 },
            { "msg-liquid-error", WHY_LQ_ERROR, SS_FAILED, ST_OFFLINE, -1, -1 },
        };
        for (size_t i = 0; i < sizeof M / sizeof M[0]; i++) {
            memset(&C, 0, sizeof C); base(); C.nsources = 0; C.next_source_id = 1; memset(&S.src, 0, sizeof S.src);
            src_state_t *q = add("liquid", "Liquid", LQ, 0, 0, 0, 0, M[i].st);
            q->why = M[i].why; q->sync_permille = M[i].pm; q->sync_block = M[i].blk;
            S.status = M[i].overall; S.have_data = false; S.last_sync = 0;
            strcpy(C.face, "deposit");          // the face chosen is not drawn until there is a balance
            both(M[i].name);
        }
        // only wallet is Liquid, no node set: nothing can be counted
        memset(&C, 0, sizeof C); base(); C.nsources = 0; C.next_source_id = 1; memset(&S.src, 0, sizeof S.src);
        src_state_t *q = add("liquid", "Liquid", LQ, 0, 0, 0, 0, SS_UNSUPPORTED);
        q->why = WHY_LQ_NOT_SET; S.status = ST_NOWALLET; S.wallet_ok = false; S.have_data = false;
        strcpy(N.ip, "192.0.2.20");
        both("msg-liquid-notset");
        // Bitcoin only, mempool server down, nothing yet: as before
        memset(&C, 0, sizeof C); base(); memset(&S.src[0], 0, sizeof S.src[0]); C.nsources = 0; C.next_source_id = 1;
        q = add("btc-desc", "Savings", BIP84, 0, 0, 0, 0, SS_FAILED);
        q->why = WHY_SERVER; S.status = ST_OFFLINE; S.have_data = false; S.last_sync = 0;
        both("msg-mempool-unreachable");
        // the only wallet's text cannot be used
        memset(&C, 0, sizeof C); base(); memset(&S.src[0], 0, sizeof S.src[0]); C.nsources = 0; C.next_source_id = 1;
        add("btc-desc", "Savings", "wpkh(xpub)", 0, 0, 0, 0, SS_INVALID);
        S.status = ST_NOWALLET; S.wallet_ok = false; S.have_data = false;
        both("msg-wallet-invalid");
        // no wallet at all, and a first check in progress: as before
        memset(&C, 0, sizeof C); base(); memset(&S.src, 0, sizeof S.src); C.nsources = 0;
        S.status = ST_NOWALLET; S.wallet_ok = false; S.have_data = false;
        both("msg-nowallet");
        base(); S.status = ST_STARTING; S.have_data = false; S.src[0].have_data = false;
        both("msg-first-sync");
        // with a balance: the bottom bar names the node
        two(); q = add("liquid", "Liquid", LQ, 2713000, 0, 6, 0, SS_STALE);
        q->why = WHY_LQ_SYNCING; q->sync_permille = 68; q->sync_block = 280781; S.status = ST_WAITING;
        both("footer-liquid-syncing");
        memset(&C, 0, sizeof C); base(); C.nsources = 0; C.next_source_id = 1; memset(&S.src, 0, sizeof S.src);
        q = add("liquid", "Liquid", LQ, 2713000, 0, 6, 0, SS_STALE);
        q->why = WHY_LQ_UNREACHABLE; S.status = ST_OFFLINE;
        both("footer-liquid-unreachable");
        base(); S.src[0].status = SS_STALE; S.src[0].why = WHY_SERVER; S.status = ST_OFFLINE;
        both("footer-mempool-unreachable");
        memset(&C, 0, sizeof C); base(); C.nsources = 0; C.next_source_id = 1; memset(&S.src, 0, sizeof S.src);
        q = add("liquid", "Liquid", LQ, 2713000, 0, 6, 0, SS_STALE);
        q->why = WHY_LQ_NOT_SET; S.status = ST_OFFLINE;
        both("footer-liquid-notset");
        memset(&N, 0, sizeof N); N.connected = true; N.rssi = -58; strcpy(N.hostname, "piggybank");
    }
    // one source failing: its last numbers stay in the total, the bottom bar says which
    six(); S.status = ST_PARTIAL; both("balance-6-partial");
    six(); S.status = ST_PARTIAL; strcpy(C.face, "stats"); both("stats-6-partial");

    s_strict = true;
    int before = s_tight;
    price_and_battery();
    balance_and_price();
    sleep_notices();
    starting_states();
    s_tight = before;
    if (s_manifest) fclose(s_manifest);
    printf("%d drawings checked, %d with layout problems; %d places where text comes within 2 px of something "
           "in drawings from before 0.4.0 (not counted)\n", s_checked, s_bad, s_tight);
    return s_bad ? 1 : 0;
}
