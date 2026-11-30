// What the panel shows: 400 x 300, landscape only.
#include "faces.h"
#include "gfx.h"
#include "st7305.h"
#include "util.h"
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>

static const config_t *C;
static const app_state_t *S;
static const net_info_t *N;
enum { W = 400, H = 300 };     // the panel, landscape
static int BAT;
static char NOTICE[80];       // faces_notice(): the bottom bar says this instead
static int NSRC;              // sources in the settings (one sample source in demo mode without any)
static sync_totals_t T;       // sums over them

#define TXT(s, x, y, size, font, align, ls) gfx_text((s), (x), (y), (size), (font), (align), (ls), 1)
#define MASK "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"   // five bullets
#define APPROX "\xE2\x89\x88 "

static int64_t total(void) { return T.confirmed + (C->include_unconfirmed ? T.pending : 0); }
static int64_t src_total(const src_state_t *r) { return r->confirmed + (C->include_unconfirmed ? r->pending : 0); }
static int coins_counted(void) { int n = T.coins_confirmed + (C->include_unconfirmed ? T.coins_pending : 0); return n < 0 ? 0 : n; }
static const char *src_label(int i)
{
    if (i >= C->nsources) return "Savings";     // demo mode without sources
    const source_cfg_t *s = &C->sources[i];
    return s->label[0] ? s->label : source_default_label(source_kind_from_id(s->kind));
}
static bool is_btc(void) { return strcmp(C->unit, "btc") == 0; }
// The price, when it is in the currency the settings ask for. Right after the currency changes, the last
// sync's price is still in the old one, so no fiat is shown until the next sync. Demo numbers are samples.
static double price(void) { return (sync_demo_active() || !strcmp(S->price_cur, C->fiat)) ? S->price : 0; }
static bool fiat_on(void) { return strcmp(C->fiat, "off") != 0 && price() > 0; }
// USD and NZD as the display unit put the fiat value first; the sats then ride along as a sub-amount.
// Without a price the faces draw as if the unit were sats.
static bool fiat_unit(void) { return config_unit_is_fiat(C->unit) && fiat_on(); }

// "$2,847.11", or "$2,847" when whole. Both USD and NZD use a plain "$"; the unit label tells them apart.
static void money(double v, bool whole, char *out, size_t n)
{
    char ints[32];
    bool neg = v < 0;
    if (neg) v = -v;
    if (whole) {
        fmt_commas((int64_t)llround(v), ints, sizeof ints);
        snprintf(out, n, "%s$%s", neg ? "-" : "", ints);
    } else {
        int64_t cents = (int64_t)llround(v * 100.0);
        fmt_commas(cents / 100, ints, sizeof ints);
        snprintf(out, n, "%s$%s.%02d", neg ? "-" : "", ints, (int)(cents % 100));
    }
}
static const char *amount(int64_t sats, char *num, size_t n)
{
    if (fiat_unit()) { money((double)sats / 1e8 * price(), false, num, n); return C->unit; }
    if (is_btc()) { fmt_btc(sats, num, n); return "BTC"; }
    fmt_commas(sats, num, n);
    return "SATS";
}
static void short_amount(int64_t sats, char *out, size_t n)
{
    if (fiat_unit()) { double v = (double)sats / 1e8 * price(); money(v, v >= 1000, out, n); }
    else if (is_btc()) { char b[32]; fmt_btc_short(sats, b, sizeof b); snprintf(out, n, "%s BTC", b); }
    else fmt_commas(sats, out, n);
}
static void fiat_of(int64_t sats, char *out, size_t n)
{
    fmt_fiat((double)sats / 1e8 * price(), C->fiat, out, n);
}
// "2,847,113 SATS", the sub-amount under a fiat value.
static void sats_line(int64_t sats, char *out, size_t n)
{
    char s[32];
    fmt_commas(sats, s, sizeof s);
    snprintf(out, n, "%s SATS", s);
}
static int start_y(int top, int bot, int block) { int y = top + (bot - top - block) / 2; return y < top ? top : y; }

/* ---------- the bitcoin price and the battery level (0.4.0) ---------- */
enum { PS_OFF, PS_PRICE, PS_SATS, PS_BOTH };             // display.price_show
enum { PW_FOOTER, PW_LINE, PW_STRIP, PW_HEADER };        // display.price_where
static int PS, PW;            // what the price display shows and where; PS_OFF when this screen does not show it
static double PX;             // the price, in PCUR; 0 = none yet
static char PCUR[4], PSYM[8]; // its currency, and how that is written ("$", "US$", "NZ$", "€" ...)
static int64_t PSPD;          // sats per one unit of PCUR (one dollar)
static bool STRIP, STRIP_BAT; // the info strip is drawn on this screen; it has the battery cell (the top bar then leaves its icon out)
#define STRIP_H 48
#define DOT " \xC2\xB7 "      // " · "

static bool battery_on(void) { return !strcmp(C->power, "battery") && strcmp(C->battery, "off") != 0; }
static int battery_level(void) { return BAT < 0 ? 0 : BAT > 100 ? 100 : BAT; }

// The price is in US dollars, or ("same") in the fiat currency the amounts use; with fiat off that is US dollars too.
// Its currency is written the way the amounts on the panel write theirs when it is the same currency ("$" beside
// "$17.28 NZD", "NZ$" beside "≈ NZ$17.28"), and as "US$" otherwise, so it cannot be read as the amounts' currency.
static void price_setup(bool shown, const char *face)
{
    const char *ps = C->price_show, *pw = C->price_where;
    PS = !strcmp(ps, "price") ? PS_PRICE : !strcmp(ps, "sats") ? PS_SATS : !strcmp(ps, "both") ? PS_BOTH : PS_OFF;
    PW = !strcmp(pw, "line") ? PW_LINE : !strcmp(pw, "strip") ? PW_STRIP : !strcmp(pw, "header") ? PW_HEADER : PW_FOOTER;
    bool same = !strcmp(C->price_in, "same") && strcmp(C->fiat, "off") != 0;
    strlcpy_safe(PCUR, same ? C->fiat : "USD", sizeof PCUR);
    PX = same ? price() : S->price_usd;
    if (fiat_on() && !strcmp(C->fiat, PCUR)) strlcpy_safe(PSYM, fiat_unit() ? "$" : fiat_symbol(PCUR), sizeof PSYM);
    else strcpy(PSYM, "US$");
    PSPD = PX > 0 ? llround(1e8 / PX) : 0;
    // no price yet: nothing of it is drawn. The Balance and Price faces show it their own way.
    if (PX <= 0 || !shown || !strcmp(face, "price") || !strcmp(face, "balance")) PS = PS_OFF;
}
// "US$80,000"
static void price_full(char *out, size_t n)
{
    char d[32];
    fmt_commas((int64_t)llround(PX), d, sizeof d);
    snprintf(out, n, "%s%s", PSYM, d);
}
// Three figures: "US$80.0K", "US$125K", "US$1.25M" (under 10,000 in full).
static void price_short(char *out, size_t n)
{
    static const char *mult[] = { "K", "M", "B" };
    double v = PX;
    int i = -1;
    if (v < 10000) { price_full(out, n); return; }
    while (v >= 999.5 && i < 2) { v /= 1000; i++; }
    snprintf(out, n, v < 9.995 ? "%s%.2f%s" : v < 99.95 ? "%s%.1f%s" : "%s%.0f%s", PSYM, v, mult[i]);
}
static void spd_num(char *out, size_t n) { fmt_commas(PSPD, out, n); }
// "1,250 SATS PER USD": sats per one unit of the price's currency, named by its code
static void spd_long(char *out, size_t n) { char q[32]; spd_num(q, sizeof q); snprintf(out, n, "%s SATS PER %s", q, PCUR); }
// The price with its currency beyond doubt: a plain "$" gets the code after it ("$140,000 NZD").
static void price_marked(char *out, size_t n)
{
    char p[48];
    price_full(p, sizeof p);
    if (!strcmp(PSYM, "$")) snprintf(out, n, "%s %s", p, PCUR); else strlcpy_safe(out, p, n);
}

// The price under the balance, as one line, or two when one does not fit in maxw. 0 when not shown there.
static int price_lines(float maxw, float size, char out[2][160])
{
    if (!PS || PW != PW_LINE) return 0;
    char p[48], a[64], b[64];
    price_full(p, sizeof p);
    snprintf(a, sizeof a, "1 BTC = %s", p);
    spd_long(b, sizeof b);
    if (PS == PS_PRICE) { strlcpy_safe(out[0], a, 160); return 1; }
    if (PS == PS_SATS) { strlcpy_safe(out[0], b, 160); return 1; }
    snprintf(out[0], 160, "%s  \xC2\xB7  %s", a, b);
    if (gfx_text_w(out[0], size, FONT_SEMI, 1) <= maxw) return 1;
    strlcpy_safe(out[0], a, 160);
    strlcpy_safe(out[1], b, 160);
    return 2;
}

// The battery icon, 24 x 12, filled to the level.
static void battery_icon(int x, int y)
{
    gfx_frame(x, y, 22, 12, 1);
    gfx_fill(x + 22, y + 4, 2, 5, 1);
    gfx_fill(x + 2, y + 2, (18 * battery_level() + 50) / 100, 8, 1);
}

// The price in the top bar, longest first: as many forms as are worth trying.
static int header_forms(char f[2][96])
{
    char k[32], q[32];
    price_short(k, sizeof k);
    spd_num(q, sizeof q);
    if (PS == PS_PRICE) { strlcpy_safe(f[0], k, 96); return 1; }
    if (PS == PS_SATS) { snprintf(f[0], 96, "%s SATS/%s", q, PCUR); snprintf(f[1], 96, "%s/%s", q, PCUR); return 2; }
    snprintf(f[0], 96, "%s" DOT "%s/%s", k, q, PCUR);
    strlcpy_safe(f[1], k, 96);                  // no room for both: the price alone
    return 2;
}

static void draw_header(void)
{
    // one source: its name, as before there could be several; more than one: the device's name, over the total
    char label[40];
    strlcpy_safe(label, NSRC == 1 ? src_label(0) : C->name, sizeof label);
    str_upper(label);
    // right to left: battery (and its percentage), Wi-Fi bars, the price; the name gets what is left
    int x = W - 10;
    if (battery_on() && !STRIP_BAT) {
        x -= 25;
        battery_icon(x, 8);
        if (!strcmp(C->battery, "percent")) {
            char p[8];
            snprintf(p, sizeof p, "%d%%", battery_level());
            x -= 4;
            TXT(p, x, 20, 16, FONT_SEMI, AL_RIGHT, 1);
            x -= (int)ceilf(gfx_text_w(p, 16, FONT_SEMI, 1));
        }
        x -= 9;
    }
    int bars = !N->connected ? 0 : N->rssi >= -55 ? 4 : N->rssi >= -67 ? 3 : N->rssi >= -78 ? 2 : 1;
    x -= 19;
    for (int i = 0; i < 4; i++) {
        int bh = 4 + i * 3;
        if (i < bars) gfx_fill(x + i * 5, 20 - bh, 3, bh, 1);
        else gfx_frame(x + i * 5, 20 - bh, 3, bh, 1);
    }
    if (PS && PW == PW_HEADER) {
        // the longest form, at 18 then 16 px, that leaves the whole name, or 120 px of a longer one; else the
        // shortest, and the name is shortened to fit
        char f[2][96];
        int nf = header_forms(f), pick = nf - 1;
        float size = 16, nw = gfx_text_w(label, 18, FONT_SEMI, 1.5f), need = nw < 120 ? nw : 120;
        for (int i = 0, done = 0; i < nf && !done; i++)
            for (float sz = 18; sz >= 16 && !done; sz -= 2)
                if (x - 10 - gfx_text_w(f[i], sz, FONT_SEMI, 1) - 27 >= need) { pick = i; size = sz; done = 1; }
        TXT(f[pick], x - 10, 21, size, FONT_SEMI, AL_RIGHT, 1);
        x -= 10 + (int)ceilf(gfx_text_w(f[pick], size, FONT_SEMI, 1));
    }
    gfx_clip(label, x - 27 < W - 90 ? x - 27 : W - 90, 18, FONT_SEMI, 1.5f);
    TXT(label, 10, 21, 18, FONT_SEMI, AL_LEFT, 1.5f);
    gfx_fill(0, 28, W, 1, 1);
}

// The first source in the settings whose last check failed. With faults_first, a fault (anything but a wait
// on a Liquid node) wins over a wait.
static const src_state_t *problem_source(bool faults_first)
{
    const src_state_t *wait = NULL;
    for (int i = 0; i < NSRC; i++) {
        const src_state_t *r = sync_result(C, S, i);
        if (!r || (r->status != SS_STALE && r->status != SS_FAILED)) continue;
        if (!faults_first || !WHY_IS_WAIT(r->why)) return r;
        if (!wait) wait = r;
    }
    return wait;
}

// Words for a problem: a headline and a line for the message screen, a short text for the bottom bar.
static void why_words(uint8_t why, const char **title, const char **line, const char **foot)
{
    switch (why) {
    case WHY_LQ_UNREACHABLE: *title = "CANNOT REACH LIQUID NODE"; *line = "CHECK THE LIQUID NODE ON THE MEMPOOL TAB"; *foot = "LIQUID NODE UNREACHABLE"; break;
    case WHY_LQ_LOGIN: *title = "LIQUID NODE REFUSED LOGIN"; *line = "CHECK ITS USERNAME AND PASSWORD ON THE MEMPOOL TAB"; *foot = "LIQUID NODE LOGIN REFUSED"; break;
    case WHY_LQ_DENIED: *title = "LIQUID NODE DENIED ACCESS"; *line = "ALLOW THE DEVICE'S CALLS IN ITS RPCWHITELIST"; *foot = "LIQUID NODE DENIED ACCESS"; break;
    case WHY_LQ_CHAIN: *title = "LIQUID NODE ON WRONG CHAIN"; *line = "CHECK THE LIQUID NODE ON THE MEMPOOL TAB"; *foot = "LIQUID NODE ON WRONG CHAIN"; break;
    case WHY_LQ_PRUNED: *title = "LIQUID NODE IS PRUNED"; *line = "IT NEEDS THE WHOLE CHAIN: SET PRUNE=0"; *foot = "LIQUID NODE IS PRUNED"; break;
    case WHY_LQ_SYNCING: *title = "LIQUID NODE SYNCING"; *line = "THE BALANCE SHOWS ONCE IT HAS CAUGHT UP"; *foot = "LIQUID NODE SYNCING"; break;
    case WHY_LQ_STARTING: *title = "LIQUID NODE STARTING"; *line = "THE BALANCE SHOWS ONCE IT IS READY"; *foot = "LIQUID NODE STARTING"; break;
    case WHY_LQ_BUSY: *title = "LIQUID NODE BUSY"; *line = "ANOTHER SCAN IS RUNNING ON IT. TRYING AGAIN SOON"; *foot = "LIQUID NODE BUSY"; break;
    case WHY_LQ_NOT_SET: *title = "ADD YOUR LIQUID NODE"; *line = "ON THE MEMPOOL TAB OF THE DASHBOARD"; *foot = "LIQUID NODE NOT SET"; break;
    case WHY_LQ_ERROR: *title = "LIQUID NODE ERROR"; *line = "DETAILS ARE ON THE WALLET TAB OF THE DASHBOARD"; *foot = "LIQUID NODE ERROR"; break;
    default: *title = "CANNOT REACH NODE"; *line = "CHECK THE MEMPOOL ADDRESS IN THE DASHBOARD"; *foot = "NODE UNREACHABLE"; break;
    }
}

// How far a syncing node is: "68.2%", else "BLOCK 280,781", else "".
static void sync_words(const src_state_t *r, char *out, size_t n)
{
    out[0] = 0;
    if (!r || r->why != WHY_LQ_SYNCING) return;
    if (r->sync_permille >= 0) snprintf(out, n, "%d.%d%%", r->sync_permille / 10, r->sync_permille % 10);
    else if (r->sync_block >= 0) { char b[20]; fmt_commas(r->sync_block, b, sizeof b); snprintf(out, n, "BLOCK %s", b); }
}

void faces_notice(const char *text) { strlcpy_safe(NOTICE, text ? text : "", sizeof NOTICE); }

// Still trying after a start (0.5.2): joining Wi-Fi, or checking the wallets. Nothing has failed yet, so nothing
// is worded as a failure. ST_OFFLINE with Wi-Fi now up and no wallet failing is the "no Wi-Fi" of a moment ago,
// about to be replaced: the check is under way.
static bool trying(void)
{
    if (ST_IS_TRYING(S->status)) return true;
    return S->status == ST_OFFLINE && N->connected && !problem_source(true);
}

static void draw_footer(void)
{
    int y = H - 26;
    char buf[128], t[16];
    bool h12 = !strcmp(C->clock, "12");
    if (NOTICE[0]) {
        gfx_fill(0, y, W, 26, 1);
        strlcpy_safe(buf, NOTICE, sizeof buf);
        gfx_clip(buf, W - 20, 16, FONT_SEMI, 1);
        gfx_text(buf, 10, H - 8, 16, FONT_SEMI, AL_LEFT, 1, 0);
        return;
    }
    if (trying()) {
        // calm, like "UPDATED": what it is doing, and how old the numbers on show are
        gfx_fill(0, y, W, 1, 1);
        bool wifi = S->status == ST_CONNECTING || (!N->connected && S->status == ST_STARTING);
        if (wifi) strcpy(buf, "CONNECTING TO WI-FI");
        else if (S->have_data) strcpy(buf, "REFRESHING");
        else if (S->progress > 0 && S->progress_of > 0) snprintf(buf, sizeof buf, "CHECKING ADDRESS %d OF %d", S->progress, S->progress_of);
        else if (S->progress > 0) snprintf(buf, sizeof buf, "CHECKING ADDRESS %d", S->progress);
        else strcpy(buf, "CONNECTING TO NODE");
        TXT(buf, 10, H - 8, 16, FONT_SEMI, AL_LEFT, 1);
        if (S->have_data && S->last_sync) {
            fmt_clock(S->last_sync, h12, t, sizeof t);
            snprintf(buf, sizeof buf, "LAST %s", t);
            TXT(buf, W - 10, H - 8, 16, FONT_SEMI, AL_RIGHT, 1);
        }
        return;
    }
    if (S->status == ST_OK) {
        gfx_fill(0, y, W, 1, 1);
        char right[40];
        fmt_clock(S->last_sync, h12, t, sizeof t);
        snprintf(right, sizeof right, "UPDATED %s", t);
        if (S->tip > 0) { char n[20]; fmt_commas(S->tip, n, sizeof n); snprintf(buf, sizeof buf, "BLOCK %s", n); }
        else strcpy(buf, "BLOCK --");
        if (PS && PW == PW_FOOTER) {
            // the price takes the block height's place. Longest first; then the time without "UPDATED";
            // then (both) the price alone
            char p[48], q[32], f[4][128];
            bool bare[4] = { false };
            int nf = 0;
            price_full(p, sizeof p);
            spd_num(q, sizeof q);
            if (PS == PS_PRICE) snprintf(f[nf++], 128, "BTC %s", p);
            else if (PS == PS_SATS) { snprintf(f[nf++], 128, "%s SATS PER %s", q, PCUR); snprintf(f[nf++], 128, "%s SATS/%s", q, PCUR); }
            else {
                snprintf(f[nf++], 128, "BTC %s" DOT "%s SATS PER %s", p, q, PCUR);
                snprintf(f[nf++], 128, "BTC %s" DOT "%s SATS/%s", p, q, PCUR);
                snprintf(f[nf], 128, "BTC %s" DOT "%s SATS/%s", p, q, PCUR); bare[nf++] = true;
                snprintf(f[nf++], 128, "BTC %s", p);
            }
            int pick = nf - 1;
            for (int i = 0; i < nf; i++)
                if (gfx_text_w(f[i], 16, FONT_SEMI, 1) + 14 + gfx_text_w(bare[i] ? t : right, 16, FONT_SEMI, 1) <= W - 20) { pick = i; break; }
            strlcpy_safe(buf, f[pick], sizeof buf);
            if (bare[pick]) strlcpy_safe(right, t, sizeof right);
        }
        TXT(buf, 10, H - 8, 16, FONT_SEMI, AL_LEFT, 1);
        TXT(right, W - 10, H - 8, 16, FONT_SEMI, AL_RIGHT, 1);
        return;
    }
    gfx_fill(0, y, W, 26, 1);
    if (S->status == ST_PARTIAL && N->connected) {
        // some sources could not be checked; their last good numbers are still in the total
        int first = -1, n = 0;
        bool part = false;
        for (int pass = 0; pass < 2 && first < 0; pass++)       // failed ones first, then incomplete ones
            for (int i = 0; i < NSRC; i++) {
                const src_state_t *r = sync_result(C, S, i);
                if (r && (pass ? r->status == SS_INCOMPLETE : (r->status == SS_STALE || r->status == SS_FAILED))) { n++; if (first < 0) first = i; part = pass; }
            }
        const src_state_t *r = first >= 0 ? sync_result(C, S, first) : NULL;
        if (r && r->have_data && !part) {
            fmt_clock(r->last_good, h12, t, sizeof t);
            snprintf(buf, sizeof buf, "LAST %s", t);
            gfx_text(buf, W - 10, H - 8, 16, FONT_SEMI, AL_RIGHT, 1, 0);
        }
        float room = W - 20 - (r && r->have_data && !part ? gfx_text_w(buf, 16, FONT_SEMI, 1) + 14 : 0);
        char what[64];
        if (n == 1 && first >= 0) {
            char lab[40];
            strlcpy_safe(lab, src_label(first), sizeof lab);
            str_upper(lab);
            const char *tail = part ? " INCOMPLETE" : " NOT UPDATED";
            gfx_clip(lab, room - gfx_text_w(tail, 16, FONT_SEMI, 1), 16, FONT_SEMI, 1);
            snprintf(what, sizeof what, "%s%s", lab, tail);
        } else snprintf(what, sizeof what, "%d WALLETS %s", n, part ? "INCOMPLETE" : "NOT UPDATED");
        gfx_text(what, 10, H - 8, 16, FONT_SEMI, AL_LEFT, 1, 0);
    } else if (S->status == ST_OFFLINE) {
        // name the server that is not answering (the mempool server or the Liquid node), not always the first
        const char *title, *line, *foot = "NODE UNREACHABLE";
        const src_state_t *pr = problem_source(true);
        if (pr) why_words(pr->why, &title, &line, &foot);
        gfx_text(N->connected ? foot : "NO WI-FI", 10, H - 8, 16, FONT_SEMI, AL_LEFT, 1, 0);
        if (S->last_sync && gfx_text_w(foot, 16, FONT_SEMI, 1) < W - 130) {
            fmt_clock(S->last_sync, h12, t, sizeof t);
            snprintf(buf, sizeof buf, "LAST %s", t);
            gfx_text(buf, W - 10, H - 8, 16, FONT_SEMI, AL_RIGHT, 1, 0);
        }
    } else if (S->status == ST_WAITING && N->connected) {
        // a wait, not a fault: say what the Liquid node is doing, and how far it has got
        const char *title, *line, *foot = "WAITING FOR THE LIQUID NODE";
        const src_state_t *pr = problem_source(false);
        if (pr) why_words(pr->why, &title, &line, &foot);
        gfx_text(foot, 10, H - 8, 16, FONT_SEMI, AL_LEFT, 1, 0);
        sync_words(pr, buf, sizeof buf);
        if (!buf[0] && S->last_sync) { fmt_clock(S->last_sync, h12, t, sizeof t); snprintf(buf, sizeof buf, "LAST %s", t); }
        if (buf[0]) gfx_text(buf, W - 10, H - 8, 16, FONT_SEMI, AL_RIGHT, 1, 0);
    } else {
        // a wait or a partial state seen without Wi-Fi: say that, with the age of the numbers
        gfx_text(N->connected ? "CONNECTING TO NODE" : "NO WI-FI", 10, H - 8, 16, FONT_SEMI, AL_LEFT, 1, 0);
        if (S->last_sync) {
            fmt_clock(S->last_sync, h12, t, sizeof t);
            snprintf(buf, sizeof buf, "LAST %s", t);
            gfx_text(buf, W - 10, H - 8, 16, FONT_SEMI, AL_RIGHT, 1, 0);
        }
    }
}

// The Balance face: the Price face turned round, so that the KEY button flips between a pair. The balance is
// the large readout, with its companion line (the sats under a fiat amount, the fiat value under sats or BTC)
// and the unconfirmed note; the bitcoin price is the small block under the rule. Without a price, the balance
// alone. The heading names the unit, so "$17.28" cannot be taken for the US$ price below it.
static void face_balance(int top, int bot)
{
    bool priv = C->privacy, fu = fiat_unit(), fo = fiat_on(), have = PX > 0, pend = C->include_unconfirmed && T.pending != 0;
    float cx = W / 2.0f;
    int tx = 16, tw = W - 32;
    char num[40], head[48], line[80] = "", note[80], pv[64], ps[64];
    const char *unit = amount(total(), num, sizeof num);
    snprintf(head, sizeof head, "%s IN %s", NSRC > 1 ? "TOTAL" : "BALANCE", unit);
    float size = gfx_fit(num, tw, 96, FONT_BOLD);
    int cap = priv ? 40 : (int)lroundf(size * 0.7f);
    if (fu) { if (priv) strcpy(line, MASK " SATS"); else sats_line(total(), line, sizeof line); }
    else if (fo) {
        if (priv) strcpy(line, APPROX MASK);
        else { char f[40]; fiat_of(total(), f, sizeof f); snprintf(line, sizeof line, APPROX "%s", f); }
    }
    if (pend) {
        if (priv) strcpy(note, "INCLUDES UNCONFIRMED");
        else { char a[40]; short_amount(T.pending, a, sizeof a); snprintf(note, sizeof note, "INCLUDES %s UNCONFIRMED", a); }
    }
    if (have) { price_marked(pv, sizeof pv); spd_long(ps, sizeof ps); }
    int y = start_y(top, bot, 13 + 16 + cap + (line[0] ? 18 + 16 : 0) + (pend ? 16 + 11 : 0) + (have ? 16 + 1 + 14 + 19 + 8 + 11 : 0));
    y += 13; TXT(head, cx, y, 17, FONT_SEMI, AL_CENTER, 1.5f);
    y += 16 + cap;
    if (priv) gfx_dots(cx, y - cap / 2.0f, 6, W / 30.0f < 13 ? W / 30.0f : 13);
    else TXT(num, cx, y, size, FONT_BOLD, AL_CENTER, 0);
    if (line[0]) { y += 18 + 16; TXT(line, cx, y, gfx_fit(line, tw, 22, FONT_SEMI), FONT_SEMI, AL_CENTER, 1); }
    if (pend) { y += 16 + 11; TXT(note, cx, y, gfx_fit(note, tw, 15, FONT_SEMI), FONT_SEMI, AL_CENTER, 1); }
    if (!have) return;
    y += 16 + 1;
    gfx_fill(tx, y, tw, 1, 1);
    y += 14 + 19;
    TXT("BITCOIN PRICE", tx, y, 15, FONT_SEMI, AL_LEFT, 1.5f);
    float lw = gfx_text_w("BITCOIN PRICE", 15, FONT_SEMI, 1.5f);
    TXT(pv, tx + tw, y, gfx_fit(pv, tw - lw - 16, 26, FONT_BOLD), FONT_BOLD, AL_RIGHT, 0);
    y += 8 + 11;
    TXT(ps, tx + tw, y, 15, FONT_SEMI, AL_RIGHT, 1);
}

static void face_goal(int top, int bot)
{
    bool priv = C->privacy, fu = fiat_unit(), on = C->goal_enabled && C->goal_sats > 0;
    int64_t goal = C->goal_sats > 0 ? C->goal_sats : 1, bal = total();
    float pct = on ? (float)((double)bal / (double)goal) : 0;
    if (pct > 1) pct = 1;
    if (pct < 0) pct = 0;
    // the pig on the left, the text beside it; the price lines go under the text
    int pw = 168, ph = 126, px = 12, py = top + (bot - top - ph) / 2, tx = px + pw + 16, tw = W - tx - 12, t0 = top, t1 = bot;
    char pl[2][160];
    int npl = price_lines(tw, 16, pl);
    gfx_pig(px, py, pw, ph, pct);

    char num[40], label[40], buf[80];
    const char *unit = amount(bal, num, sizeof num);
    float size = gfx_fit(num, tw, 64, FONT_BOLD);
    int cap = priv ? 22 : (int)lroundf(size * 0.7f);
    strlcpy_safe(label, on ? (C->goal_label[0] ? C->goal_label : "Goal") : "No goal set", sizeof label);
    str_upper(label);
    gfx_clip(label, tw, 17, FONT_SEMI, 1.5f);

    int block = 13 + 14 + cap + 9 + 12;
    if (on) block += 18 + 14 + 13 + 20 + (priv ? 0 : 11 + 12);
    else block += 18 + 12;
    if (npl) block += 16 + 12 + (npl - 1) * (8 + 12);
    int y = start_y(t0, t1, block);
    y += 13; TXT(label, tx, y, 17, FONT_SEMI, AL_LEFT, 1.5f);
    y += 14 + cap;
    if (priv) gfx_dots(tx + 40, y - cap / 2.0f, 6, 6); else TXT(num, tx, y, size, FONT_BOLD, AL_LEFT, 0);
    y += 9 + 12; TXT(unit, tx, y, 16, FONT_SEMI, AL_LEFT, 3);
    if (fu && !priv) { sats_line(bal, buf, sizeof buf); TXT(buf, tx + tw, y, gfx_fit(buf, tw - 72, 16, FONT_SEMI), FONT_SEMI, AL_RIGHT, 1); }
    if (on) {
        y += 18 + 14;
        gfx_frame(tx, y - 14, tw, 14, 1);
        gfx_fill(tx + 2, y - 12, (int)lroundf((tw - 4) * pct), 10, 1);
        y += 13 + 20;
        snprintf(buf, sizeof buf, pct >= 1 ? "%.0f%%" : "%.1f%%", pct * 100);
        TXT(buf, tx, y, 28, FONT_BOLD, AL_LEFT, 0);
        if (!priv) {
            char g[40]; short_amount(goal, g, sizeof g);
            snprintf(buf, sizeof buf, "OF %s", g);
            TXT(buf, tx + tw, y, 16, FONT_SEMI, AL_RIGHT, 1);
            y += 11 + 12;
            if (goal > bal) { short_amount(goal - bal, g, sizeof g); snprintf(buf, sizeof buf, "%s TO GO", g); }
            else strcpy(buf, "GOAL REACHED");
            TXT(buf, tx, y, 16, FONT_SEMI, AL_LEFT, 1);
        }
    } else {
        y += 18 + 12;
        TXT("ADD ONE IN WALLET SETTINGS", tx, y, 15, FONT_SEMI, AL_LEFT, 1);
    }
    for (int i = 0; i < npl; i++) {
        y += i ? 8 + 12 : 16 + 12;
        TXT(pl[i], tx, y, 16, FONT_SEMI, AL_LEFT, 1);
    }
}

// A row of cells above the bottom bar, a small label over each value: the price, sats per dollar, the battery.
static void draw_strip(int y0)
{
    struct { char lab[2][32], val[2][48]; bool bat; } cell[3];
    int n = 0;
    memset(cell, 0, sizeof cell);
    if (PS != PS_SATS) {
        strcpy(cell[n].lab[0], "BTC PRICE");
        price_full(cell[n].val[0], sizeof cell[n].val[0]);
        price_short(cell[n].val[1], sizeof cell[n].val[1]);
        n++;
    }
    if (PS != PS_PRICE) {
        // a narrow cell has "SATS/USD"
        snprintf(cell[n].lab[0], sizeof cell[n].lab[0], "SATS PER %s", PCUR);
        snprintf(cell[n].lab[1], sizeof cell[n].lab[1], "SATS/%s", PCUR);
        spd_num(cell[n].val[0], sizeof cell[n].val[0]);
        n++;
    }
    if (STRIP_BAT) { strcpy(cell[n].lab[0], "BATTERY"); cell[n].bat = true; n++; }
    gfx_fill(0, y0, W, 1, 1);
    float cw = (float)W / n;
    for (int i = 0; i < n; i++) {
        float cx = cw * i + cw / 2, inner = cw - 12;
        const char *lab = cell[i].lab[0];
        if (gfx_text_w(lab, 15, FONT_SEMI, 1.5f) > inner && cell[i].lab[1][0]) lab = cell[i].lab[1];
        TXT(lab, cx, y0 + 18, 15, FONT_SEMI, AL_CENTER, 1.5f);
        if (cell[i].bat) {
            // the icon, and the percentage when that is chosen
            char p[8];
            bool pct = !strcmp(C->battery, "percent");
            snprintf(p, sizeof p, "%d%%", battery_level());
            float w = pct ? 6 + gfx_text_w(p, 22, FONT_BOLD, 0) : 0, x = roundf(cx - (24 + w) / 2);
            battery_icon((int)x, y0 + 28);
            if (pct) TXT(p, x + 30, y0 + 42, 22, FONT_BOLD, AL_LEFT, 0);
        } else {
            // the value in full at 22 px, down to 18; then the short form
            const char *v = cell[i].val[0];
            float size = gfx_fit(v, inner, 22, FONT_BOLD);
            if (size < 18 && cell[i].val[1][0]) { v = cell[i].val[1]; size = gfx_fit(v, inner, 22, FONT_BOLD); }
            TXT(v, cx, y0 + 42, size, FONT_BOLD, AL_CENTER, 0);
        }
        if (i) gfx_fill((int)lroundf(cw * i), y0 + 8, 1, STRIP_H - 14, 1);
    }
}

// The Price face: the bitcoin price large, sats per dollar beneath, the wallet total small with the same
// companion line as on the Balance face (the sats under a fiat amount, the fiat value under sats or BTC).
static void face_price(int top, int bot)
{
    bool priv = C->privacy, fu = fiat_unit(), fo = fiat_on(), have = PX > 0, sub = (fu || fo) && !priv;
    float cx = W / 2.0f;
    int tx = 16, tw = W - 32;
    char big[48], line[64], head[40], buf[80], num[40];
    // a plain "$" could be either dollar: then the heading says which
    if (!strcmp(PSYM, "$")) snprintf(head, sizeof head, "BITCOIN PRICE IN %s", PCUR); else strcpy(head, "BITCOIN PRICE");
    if (have) {
        char q[32];
        price_full(big, sizeof big);
        spd_num(q, sizeof q);
        snprintf(line, sizeof line, "%s SATS PER %s", q, PCUR);
    } else strcpy(big, "NOT KNOWN YET");
    float size = gfx_fit(big, tw, have ? 96 : 40, FONT_BOLD);
    int cap = (int)lroundf(size * 0.7f);
    int y = start_y(top, bot, 13 + 16 + cap + (have ? 18 + 16 : 0) + 16 + 1 + 14 + 19 + (sub ? 8 + 11 : 0));
    y += 13; TXT(head, cx, y, 17, FONT_SEMI, AL_CENTER, 1.5f);
    y += 16 + cap; TXT(big, cx, y, size, FONT_BOLD, AL_CENTER, 0);
    if (have) { y += 18 + 16; TXT(line, cx, y, gfx_fit(line, tw, 22, FONT_SEMI), FONT_SEMI, AL_CENTER, 1); }
    y += 16 + 1;
    gfx_fill(tx, y, tw, 1, 1);
    y += 14 + 19;
    TXT(NSRC > 1 ? "TOTAL" : "BALANCE", tx, y, 15, FONT_SEMI, AL_LEFT, 1.5f);
    if (priv) strcpy(buf, MASK);
    else { const char *unit = amount(total(), num, sizeof num); snprintf(buf, sizeof buf, "%s %s", num, unit); }
    TXT(buf, tx + tw, y, gfx_fit(buf, tw - 90, 26, FONT_BOLD), FONT_BOLD, AL_RIGHT, 0);
    if (sub) {
        y += 8 + 11;
        if (fu) sats_line(total(), buf, sizeof buf);
        else { char f[40]; fiat_of(total(), f, sizeof f); snprintf(buf, sizeof buf, APPROX "%s", f); }
        TXT(buf, tx + tw, y, 15, FONT_SEMI, AL_RIGHT, 1);
    }
}

// di: the settings index of the source whose address is shown (the first one that has one).
static void face_deposit(int top, int bot, int di)
{
    const src_state_t *r = sync_result(C, S, di);
    bool priv = C->privacy, sub = fiat_unit() && !priv;
    const char *addr = r->next_addr;
    int alen = strlen(addr), per = 3, fs = 16, lh = 11, gap = 8;
    if (alen > 64) { per = 4; fs = 12; lh = 9; gap = 5; }      // a Liquid confidential address: 80 to 110 characters
    int ngroups = (alen + 3) / 4, nlines = (ngroups + per - 1) / per;
    // the code on the left, the address and the total beside it
    int qs = bot - top - 16, qx, qy, tx, tw, t0 = top, t1 = bot;
    if (qs > 198) qs = 198;
    qx = 10; qy = top + (bot - top - qs) / 2; tx = qx + qs + 14; tw = W - tx - 10;

    // bech32 addresses can be upper-cased, which lets the QR use its compact alphanumeric mode
    char uri[160];
    const char *scheme = r->kind == SRC_LIQUID ? "liquidnetwork" : "bitcoin";
    if (!strncmp(addr, "bc1", 3) || !strncmp(addr, "tb1", 3)) { snprintf(uri, sizeof uri, "%s:%s", scheme, addr); str_upper(uri); }
    else snprintf(uri, sizeof uri, "%s:%s", scheme, addr);
    gfx_qr(uri, qx, qy, qs, C->invert);

    char buf[80], num[40], name[80] = "";
    if (NSRC > 1) {
        // several sources: say which one this address belongs to, on its own line when it does not fit beside
        char lab[40], idx[16] = "";
        if (r->next_idx >= 0) snprintf(idx, sizeof idx, " #%d", r->next_idx);
        strlcpy_safe(lab, src_label(di), sizeof lab);
        str_upper(lab);
        snprintf(buf, sizeof buf, "DEPOSIT TO %s%s", lab, idx);
        if (gfx_text_w(buf, 17, FONT_SEMI, 1.5f) > tw) {
            strcpy(buf, "DEPOSIT TO");
            gfx_clip(lab, tw - gfx_text_w(idx, 17, FONT_SEMI, 1.5f) - 4, 17, FONT_SEMI, 1.5f);
            snprintf(name, sizeof name, "%s%s", lab, idx);
        }
    } else if (r->next_idx >= 0) snprintf(buf, sizeof buf, "DEPOSIT TO #%d", r->next_idx);
    else strcpy(buf, "DEPOSIT ADDRESS");
    int y = start_y(t0, t1, 13 + (name[0] ? 8 + 13 : 0) + 13 + nlines * lh + (nlines - 1) * gap + 16 + 1 + 14 + 19 + (sub ? 8 + 11 : 0));
    y += 13;
    TXT(buf, tx, y, 17, FONT_SEMI, AL_LEFT, 1.5f);
    if (name[0]) { y += 8 + 13; TXT(name, tx, y, 17, FONT_SEMI, AL_LEFT, 1.5f); }
    for (int ln = 0; ln < nlines; ln++) {
        int o = 0;
        for (int gi = ln * per; gi < (ln + 1) * per && gi < ngroups; gi++) {
            if (o) buf[o++] = ' ';
            for (int k = gi * 4; k < gi * 4 + 4 && k < alen; k++) buf[o++] = addr[k];
        }
        buf[o] = 0;
        y += (ln ? gap : 13) + lh;
        TXT(buf, tx, y, fs, FONT_MONO, AL_LEFT, 0);
    }
    y += 16 + 1;
    gfx_fill(tx, y, tw, 1, 1);
    y += 14 + 19;
    TXT(NSRC > 1 ? "TOTAL" : "HOLDS", tx, y, 15, FONT_SEMI, AL_LEFT, 1.5f);
    if (priv) strcpy(buf, MASK);
    else { const char *unit = amount(total(), num, sizeof num); snprintf(buf, sizeof buf, "%s %s", num, unit); }
    TXT(buf, tx + tw, y, gfx_fit(buf, tw - 62, 26, FONT_BOLD), FONT_BOLD, AL_RIGHT, 0);
    if (sub) {
        y += 8 + 11;
        sats_line(total(), buf, sizeof buf);
        TXT(buf, tx + tw, y, 15, FONT_SEMI, AL_RIGHT, 1);
    }
}

// Several sources: the total, then one row per source, then as many of the usual rows as still fit.
static void face_stats_sources(int top, int bot)
{
    bool priv = C->privacy, fu = fiat_unit(), fo = fiat_on();
    int max_rows = 7;
    struct { char k[48], v[48]; bool src, old, part, word; } rows[16];
    int n = 0;
    char num[40], a[40];
    const char *unit = amount(total(), num, sizeof num);
    memset(rows, 0, sizeof rows);
    strcpy(rows[n].k, "TOTAL");
    if (priv) strcpy(rows[n].v, MASK); else snprintf(rows[n].v, 48, "%s %s", num, unit);
    n++;
    // the usual rows, most useful first; as many as fit go in
    char extra[5][2][48];
    int ne = 0, room = max_rows - 1 - NSRC, sats_row = -1;
    if (fu) { strcpy(extra[ne][0], "IN SATS"); if (priv) strcpy(extra[ne][1], MASK); else fmt_commas(total(), extra[ne][1], 48); sats_row = ne++; }
    else if (fo) { strcpy(extra[ne][0], "VALUE"); if (priv) strcpy(extra[ne][1], MASK); else fiat_of(total(), extra[ne][1], 48); sats_row = ne++; }
    int unconf = ne;
    strcpy(extra[ne][0], "UNCONFIRMED");
    if (T.pending == 0) strcpy(extra[ne][1], "NONE");
    else if (priv) strcpy(extra[ne][1], MASK);
    else { short_amount(T.pending, a, sizeof a); snprintf(extra[ne][1], 48, "%s%s", T.pending > 0 ? "+" : "", a); }
    ne++;
    int coins = ne;
    strcpy(extra[ne][0], "COINS");
    snprintf(extra[ne][1], 48, "%d %s", coins_counted(), coins_counted() == 1 ? "UTXO" : "UTXOS");
    ne++;
    int fee = ne;
    strcpy(extra[ne][0], "FEE NOW");
    if (S->fee > 0) snprintf(extra[ne][1], 48, "%d sat/vB", S->fee); else strcpy(extra[ne][1], "--");
    ne++;
    int btc = -1;
    if (fo) { btc = ne; strcpy(extra[ne][0], "1 BTC"); fiat_of(100000000, extra[ne][1], 48); ne++; }
    bool take[5] = { false };
    for (int i = 0; i < ne && i < room; i++) take[i] = true;   // extra[] is already in order of usefulness
    if (sats_row >= 0 && take[sats_row]) { strcpy(rows[n].k, extra[sats_row][0]); strcpy(rows[n].v, extra[sats_row][1]); n++; }
    for (int i = 0; i < NSRC; i++) {
        const src_state_t *r = sync_result(C, S, i);
        strlcpy_safe(rows[n].k, src_label(i), sizeof rows[n].k);
        str_upper(rows[n].k);
        rows[n].src = true;
        rows[n].word = true;                                               // a state, not an amount
        if (!r) strcpy(rows[n].v, "CHECKING");
        else if (r->status == SS_UNSUPPORTED) strcpy(rows[n].v, "NOT SUPPORTED YET");
        else if (r->status == SS_INVALID) strcpy(rows[n].v, "NEEDS FIXING");
        else if (!r->have_data) strcpy(rows[n].v, r->status == SS_FAILED ? "NOT REACHED" : "CHECKING");
        else {
            rows[n].word = false;
            if (priv) strcpy(rows[n].v, MASK); else amount(src_total(r), rows[n].v, 48);
            rows[n].old = r->status == SS_STALE;
            rows[n].part = r->status == SS_INCOMPLETE;
        }
        n++;
    }
    int order[4] = { coins, unconf, btc, fee };
    for (int j = 0; j < 4; j++) {
        int i = order[j];
        if (i < 0 || !take[i]) continue;
        strcpy(rows[n].k, extra[i][0]); strcpy(rows[n].v, extra[i][1]); n++;
    }

    float rh = (float)(bot - top) / n;
    float big = rh >= 38 ? 26 : 24, small = rh >= 38 ? 22 : 20;
    for (int i = 0; i < n; i++) {
        int base = (int)lroundf(top + rh * i + rh / 2 + 8);
        int lx = rows[i].src ? 22 : 12;
        if (rows[i].src) gfx_fill(12, base - 9, 4, 4, 1);                  // bullet: a part of the total
        float lw_max = (W - 24) * 0.5f - (lx - 12);
        gfx_clip(rows[i].k, lw_max, 15, FONT_SEMI, 1.5f);
        TXT(rows[i].k, lx, base - 1, 15, FONT_SEMI, AL_LEFT, 1.5f);
        float lw = gfx_text_w(rows[i].k, 15, FONT_SEMI, 1.5f);
        if (rows[i].old || rows[i].part) {
            // OLD: the last check failed, these are the last good numbers. PART: some coins could not be read.
            const char *tag = rows[i].old ? "OLD" : "PART";
            int tx = (int)lroundf(lx + lw + 8), tw = (int)lroundf(gfx_text_w(tag, 12, FONT_SEMI, 1)) + 8;
            gfx_fill(tx, base - 13, tw, 15, 1);
            gfx_text(tag, tx + 4, base - 1, 12, FONT_SEMI, AL_LEFT, 1, 0);
            lw += 8 + tw;
        }
        float room = W - 24 - (lx - 12) - lw - 14;
        if (rows[i].word) {
            gfx_clip(rows[i].v, room, 15, FONT_SEMI, 1.5f);
            TXT(rows[i].v, W - 12, base - 1, 15, FONT_SEMI, AL_RIGHT, 1.5f);
        } else {
            float vs = rows[i].src ? small : big;
            TXT(rows[i].v, W - 12, base, gfx_fit(rows[i].v, room, vs, FONT_BOLD), FONT_BOLD, AL_RIGHT, 0);
        }
        if (i) gfx_dotted(12, W - 12, (int)lroundf(top + rh * i));
    }
}

static void face_stats(int top, int bot)
{
    if (NSRC > 1) { face_stats_sources(top, bot); return; }
    bool priv = C->privacy, fu = fiat_unit(), fo = fiat_on();
    char rows[6][2][48];
    int n = 0;
    char num[40], a[40];
    const char *unit = amount(total(), num, sizeof num);
    strcpy(rows[n][0], "BALANCE");
    if (priv) strcpy(rows[n][1], MASK); else snprintf(rows[n][1], 48, "%s %s", num, unit);
    n++;
    if (fu) {
        strcpy(rows[n][0], "IN SATS");
        if (priv) strcpy(rows[n][1], MASK); else fmt_commas(total(), rows[n][1], 48);
        n++;
    } else if (fo) {
        strcpy(rows[n][0], "VALUE");
        if (priv) strcpy(rows[n][1], MASK); else fiat_of(total(), rows[n][1], 48);
        n++;
    }
    strcpy(rows[n][0], "COINS");
    snprintf(rows[n][1], 48, "%d %s", coins_counted(), coins_counted() == 1 ? "UTXO" : "UTXOS");
    n++;
    strcpy(rows[n][0], "UNCONFIRMED");
    if (T.pending == 0) strcpy(rows[n][1], "NONE");
    else if (priv) strcpy(rows[n][1], MASK);
    else { short_amount(T.pending, a, sizeof a); snprintf(rows[n][1], 48, "%s%s", T.pending > 0 ? "+" : "", a); }
    n++;
    if (fo) { strcpy(rows[n][0], "1 BTC"); fiat_of(100000000, rows[n][1], 48); n++; }
    strcpy(rows[n][0], "FEE NOW");
    if (S->fee > 0) snprintf(rows[n][1], 48, "%d sat/vB", S->fee); else strcpy(rows[n][1], "--");
    n++;

    float rh = (float)(bot - top) / n;
    for (int i = 0; i < n; i++) {
        int base = (int)lroundf(top + rh * i + rh / 2 + 9);
        TXT(rows[i][0], 12, base - 1, 15, FONT_SEMI, AL_LEFT, 1.5f);
        float lw = gfx_text_w(rows[i][0], 15, FONT_SEMI, 1.5f);
        TXT(rows[i][1], W - 12, base, gfx_fit(rows[i][1], W - 24 - lw - 14, 26, FONT_BOLD), FONT_BOLD, AL_RIGHT, 0);
        if (i) gfx_dotted(12, W - 12, (int)lroundf(top + rh * i));
    }
}

static void screen_setup(void)
{
    int qs = 168, qx = 12, qy = (H - qs) / 2, tx = qx + qs + 18, tw = W - tx - 12, t0 = 0, t1 = H;
    char wifi[80];
    snprintf(wifi, sizeof wifi, "WIFI:T:nopass;S:%s;;", N->ap_ssid);
    gfx_qr(wifi, qx, qy, qs, C->invert);
    int y = start_y(t0, t1, 22 + 22 + 11 + 9 + 17 + 20 + 11 + 9 + 17 + 20 + 11);
    y += 22; TXT("SET UP", tx, y, 32, FONT_BOLD, AL_LEFT, 0);
    y += 22 + 11; TXT("1  JOIN THIS WI-FI", tx, y, 15, FONT_SEMI, AL_LEFT, 1.5f);
    y += 9 + 17; TXT(N->ap_ssid, tx, y, gfx_fit(N->ap_ssid, tw, 24, FONT_BOLD), FONT_BOLD, AL_LEFT, 0);
    y += 20 + 11; TXT("2  OPEN IN A BROWSER", tx, y, 15, FONT_SEMI, AL_LEFT, 1.5f);
    y += 9 + 17; TXT("192.168.4.1", tx, y, 24, FONT_BOLD, AL_LEFT, 0);
    y += 20 + 11; TXT("3  ADD WI-FI AND WALLET", tx, y, 15, FONT_SEMI, AL_LEFT, 1.5f);
}

// Pig plus two or three lines of text, used when there is no balance to show yet.
static void screen_message(int top, int bot, const char *title, const char *line, const char *big)
{
    int pw = 136, ph = 102;
    float cx = W / 2.0f, ts = 28;
    while (ts > 18 && gfx_text_w(title, ts, FONT_BOLD, 1) > W - 24) ts -= 2;    // a long headline gets smaller
    // a line too wide for the panel goes on two lines, split at the space nearest its middle
    char l1[96], l2[96] = "";
    strlcpy_safe(l1, line, sizeof l1);
    if (gfx_text_w(l1, 15, FONT_SEMI, 1.5f) > W - 24) {
        int n = (int)strlen(l1), best = -1;
        for (int i = 0; i < n; i++) if (l1[i] == ' ' && (best < 0 || abs(i - n / 2) < abs(best - n / 2))) best = i;
        if (best > 0) { strlcpy_safe(l2, l1 + best + 1, sizeof l2); l1[best] = 0; }
    }
    int y = start_y(top, bot, ph + 20 + 20 + 16 + 11 + (l2[0] ? 9 + 11 : 0) + (big ? 11 + 15 : 0));
    gfx_pig((W - pw) / 2, y, pw, ph, 0);
    y += ph + 20 + 20;
    TXT(title, cx, y, ts, FONT_BOLD, AL_CENTER, 1);
    y += 16 + 11;
    TXT(l1, cx, y, 15, FONT_SEMI, AL_CENTER, 1.5f);
    if (l2[0]) { y += 9 + 11; TXT(l2, cx, y, 15, FONT_SEMI, AL_CENTER, 1.5f); }
    if (big) {
        y += 11 + 15;
        TXT(big, cx, y, gfx_fit(big, W - 28, 22, FONT_BOLD), FONT_BOLD, AL_CENTER, 0);
    }
}

void faces_render(const config_t *c, const app_state_t *s, const net_info_t *n, int bat_pct)
{
    C = c; S = s; N = n; BAT = bat_pct;
    NSRC = sync_source_count(c, s);
    sync_totals(c, s, &T);
    gfx_begin(W, H);

    bool setup = n->setup_ap && !n->connected && !sync_demo_active();
    // which face is drawn (the Deposit face needs a source with an address, else it is the Balance face)
    int di = sync_deposit_source(c, s);
    const char *face = !strcmp(c->face, "goal") || !strcmp(c->face, "stats") || !strcmp(c->face, "price") ? c->face
                     : !strcmp(c->face, "deposit") && di >= 0 ? "deposit" : "balance";
    price_setup(!setup && s->wallet_ok && s->have_data, face);
    // the info strip: not on the Deposit face, which needs the room for its code (nor on the Balance and Price faces)
    STRIP = PS && PW == PW_STRIP && strcmp(face, "deposit") != 0;
    STRIP_BAT = STRIP && battery_on();
    if (setup) {
        screen_setup();
    } else {
        bool footer = c->show_footer || s->status != ST_OK || NOTICE[0];
        int top = c->show_header ? 29 : 0, bot = footer ? H - 26 : H;
        if (c->show_header) draw_header();
        if (!s->wallet_ok) {
            char where[64];
            if (n->ip[0]) snprintf(where, sizeof where, "%s.local  or  %s", n->hostname, n->ip);
            else snprintf(where, sizeof where, "%s.local", n->hostname);
            // wallets are set, but none can be counted: say why rather than "no wallet"
            bool needs_node = false, invalid = false;
            for (int i = 0; i < NSRC; i++) {
                const src_state_t *r = sync_result(c, s, i);
                if (r && r->why == WHY_LQ_NOT_SET) needs_node = true;
                if (r && r->status == SS_INVALID) invalid = true;
            }
            if (c->nsources && needs_node) screen_message(top, H, "ADD YOUR LIQUID NODE", "ON THE MEMPOOL TAB OF THE DASHBOARD", where);
            else if (c->nsources && invalid) screen_message(top, H, "WALLET NEEDS FIXING", "SEE THE WALLET TAB OF THE DASHBOARD", where);
            else screen_message(top, H, "NO WALLET YET", "OPEN THE DASHBOARD TO ADD ONE", where);
        } else if (!s->have_data) {
            // nothing to show yet: the chosen face waits for the first balance; say what is holding it up
            const src_state_t *pr = !trying() && (s->status == ST_OFFLINE || s->status == ST_WAITING) ? problem_source(s->status == ST_OFFLINE) : NULL;
            if (pr) {
                const char *title, *line, *foot;
                char big[24];
                why_words(pr->why, &title, &line, &foot);
                sync_words(pr, big, sizeof big);
                screen_message(top, bot, title, line, big[0] ? big : NULL);
            } else if (s->status == ST_OFFLINE && !n->connected) screen_message(top, bot, "NO WI-FI", "IT KEEPS TRYING TO JOIN THE NETWORK", NULL);
            else if (s->status == ST_OFFLINE && !trying()) screen_message(top, bot, "CANNOT REACH NODE", "CHECK THE MEMPOOL ADDRESS IN THE DASHBOARD", NULL);
            else screen_message(top, bot, "FIRST SYNC", NSRC > 1 ? "CHECKING YOUR WALLETS" : "CHECKING YOUR WALLET", NULL);
            draw_footer();
        } else {
            int fb = STRIP ? bot - STRIP_H : bot;
            if (!strcmp(face, "goal")) face_goal(top, fb);
            else if (!strcmp(face, "deposit")) face_deposit(top, fb, di);
            else if (!strcmp(face, "stats")) face_stats(top, fb);
            else if (!strcmp(face, "price")) face_price(top, fb);
            else face_balance(top, fb);
            if (STRIP) draw_strip(fb);
            if (footer) draw_footer();
        }
    }
    st7305_show(gfx_pixels(), W, H, c->flip, c->invert);
}
