// Settings: upgrade from the single-wallet format, the source list operations, and refusing writes from
// out-of-date pages. The fixtures in fixtures/ were written by firmware 0.1.0's own config.c.
#include "check.h"
#include "config.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <stdlib.h>
#include <stdarg.h>

// Public test vectors only: the BIP84/BIP86 descriptors are the "abandon ... about" test wallet, ELIP150 is
// ELIP-150 test vector 6. None of them is a real wallet.
#define BIP84 "wpkh([73c5da0a/84h/0h/0h]xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V/<0;1>/*)#qf45pmyh"
#define BIP86 "tr(xpub6BgBgsespWvERF3LHQu6CnqdvfEvtMcQjYrcRzx53QJjSxarj2afYWcLteoGVky7D3UKDP9QyrLprQ3VCECoY49yfdDEHGCtMMj92pReUsQ/<0;1>/*)"
#define ELIP150 "ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),elwpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH))#545pl285"
#define LIQUID_RANGED "ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),elwpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/<0;1>/*))#lpjmtgvt"

static config_t c;
static config_change_t ch;
static char err[200];

static char *slurp(const char *dir, const char *name)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { printf("cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = calloc(1, n + 1);
    fread(b, 1, n, f);
    fclose(f);
    while (n > 0 && (b[n - 1] == '\n' || b[n - 1] == '\r')) b[--n] = 0;
    return b;
}

// Applies a request the way POST /api/config does. Returns ok.
static bool post(const char *fmt, ...)
{
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    cJSON *j = cJSON_Parse(buf);
    if (!j) { printf("bad test JSON: %s\n", buf); exit(2); }
    err[0] = 0;
    bool ok = config_apply_json(j, err, sizeof err, &ch);
    cJSON_Delete(j);
    config_snapshot(&c);
    return ok;
}

static const source_cfg_t *src(int id) { return config_source(&c, id); }
// The 0.4.0 display settings, as /api/config shows them, at their defaults.
static bool price_defaults(const cJSON *api)
{
    const cJSON *d = cJSON_GetObjectItem(api, "display");
    const char *want[][2] = { { "price_show", "off" }, { "price_in", "usd" }, { "price_where", "footer" }, { "battery", "icon" } };
    for (int i = 0; i < 4; i++) {
        const cJSON *v = cJSON_GetObjectItem(d, want[i][0]);
        if (!cJSON_IsString(v) || strcmp(v->valuestring, want[i][1])) { printf("  display.%s is %s\n", want[i][0], cJSON_IsString(v) ? v->valuestring : "missing"); return false; }
    }
    // 0.5.0: sleeping between refreshes off, hourly on battery
    const cJSON *dv = cJSON_GetObjectItem(api, "device");
    if (!cJSON_IsFalse(cJSON_GetObjectItem(dv, "sleep")) || cJSON_GetObjectItem(dv, "battery_minutes")->valueint != 60) {
        printf("  device.sleep / battery_minutes not at their defaults\n");
        return false;
    }
    return true;
}
static int order_is(int a, int b, int d)
{
    int want[3] = { a, b, d }, n = d ? 3 : b ? 2 : a ? 1 : 0;
    if (c.nsources != n) return 0;
    for (int i = 0; i < n; i++) if (c.sources[i].id != want[i]) return 0;
    return 1;
}

static char *api_text(void)
{
    cJSON *j = config_to_json();
    cJSON_DeleteItemFromObject(j, "config_gen");
    char *t = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    return t;
}

int main(int argc, char **argv)
{
    const char *fx = argc > 1 ? argv[1] : "tests/host/fixtures";

    /* ===== upgrade: settings stored by firmware 0.1.0 ===== */
    char *old = slurp(fx, "old-config.json");
    host_nvs_put("cfg", old);
    config_init();
    config_snapshot(&c);
    cJSON *o = cJSON_Parse(old), *ow = cJSON_GetObjectItem(o, "wallet");
    CHECK("upgrade: the old wallet becomes a one-item list", c.nsources == 1, "nsources=%d", c.nsources);
    const source_cfg_t *s1 = &c.sources[0];
    CHECK("upgrade: id 1, kind btc-desc", s1->id == 1 && !strcmp(s1->kind, "btc-desc"), "id=%d kind=%s", s1->id, s1->kind);
    CHECK("upgrade: label kept", !strcmp(s1->label, cJSON_GetObjectItem(ow, "label")->valuestring), "label=%s", s1->label);
    CHECK("upgrade: descriptor kept exactly", !strcmp(s1->text, cJSON_GetObjectItem(ow, "descriptor")->valuestring), "text=%s", s1->text);
    CHECK("upgrade: address type kept", !strcmp(s1->script_type, cJSON_GetObjectItem(ow, "script_type")->valuestring), "script=%s", s1->script_type);
    CHECK("upgrade: next id is 2", c.next_source_id == 2, "next=%d", c.next_source_id);
    // every other setting: each key of the old document against what the device now reports
    cJSON *api = config_to_json();
    const char *secs[] = { "wallet", "mempool", "display", "device" };
    int compared = 0, wrong = 0;
    for (int i = 0; i < 4; i++) {
        const cJSON *item;
        cJSON_ArrayForEach(item, cJSON_GetObjectItem(o, secs[i])) {
            const char *k = item->string;
            if (!strcmp(secs[i], "wallet") && (!strcmp(k, "label") || !strcmp(k, "descriptor") || !strcmp(k, "script_type"))) continue;
            if (!strcmp(k, "orientation")) continue;          // landscape only since 0.4.2: the stored value is ignored
            bool same;
            if (!strcmp(k, "pass_hash")) same = !strcmp(c.pass_hash, item->valuestring);
            else if (!strcmp(k, "wifi_pass")) same = !strcmp(c.wifi_pass, item->valuestring);
            else same = cJSON_Compare(item, cJSON_GetObjectItem(cJSON_GetObjectItem(api, secs[i]), k), true);
            compared++;
            if (!same) { wrong++; printf("  differs after upgrade: %s.%s\n", secs[i], k); }
        }
    }
    CHECK("upgrade: every other setting intact", wrong == 0 && compared >= 30, "%d of %d keys differ", wrong, compared);
    printf("  (%d settings compared one by one)\n", compared);
    const cJSON *jsrc = cJSON_GetArrayItem(cJSON_GetObjectItem(api, "sources"), 0);
    CHECK("upgrade: /api/config shows the list", jsrc && cJSON_GetObjectItem(jsrc, "id")->valueint == 1 &&
          !strcmp(cJSON_GetObjectItem(jsrc, "kind")->valuestring, "btc-desc"), "no source in api json");
    CHECK("upgrade: /api/config has no single-wallet fields", !cJSON_GetObjectItem(cJSON_GetObjectItem(api, "wallet"), "descriptor") &&
          !cJSON_GetObjectItem(cJSON_GetObjectItem(api, "wallet"), "label"), "legacy keys still in the API");
    CHECK("upgrade: nothing written to flash just by loading", !strcmp(host_nvs_text("cfg"), old), "the stored text changed at load");
    CHECK("upgrade: the 0.4.0 price and battery settings and the 0.5.0 sleep settings at their defaults", price_defaults(api), "%s", "see display section");
    CHECK("upgrade: 0.1.0 settings saying portrait load, the orientation is ignored", !strcmp(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "display"), "orientation")->valuestring, "portrait") &&
          !cJSON_GetObjectItem(cJSON_GetObjectItem(api, "display"), "orientation"), "orientation still in /api/config");
    cJSON_Delete(api);

    // the first save writes the new format, and reading that back gives the same settings
    char *before = api_text();
    CHECK("save after upgrade", post("{\"display\":{\"face\":\"stats\"}}"), "%s", err);
    const char *saved = host_nvs_text("cfg");
    cJSON *sj = cJSON_Parse(saved);
    CHECK("saved format has the list and the next id", cJSON_IsArray(cJSON_GetObjectItem(sj, "sources")) && cJSON_GetObjectItem(sj, "next_source_id"),
          "%s", saved);
    CHECK("saved format keeps the first descriptor where 0.1.0 looks (going back to old firmware still finds the wallet)",
          !strcmp(cJSON_GetObjectItem(cJSON_GetObjectItem(sj, "wallet"), "descriptor")->valuestring, s1->text), "%s", saved);
    cJSON_Delete(sj);
    config_init();
    char *after = api_text();
    CHECK("reload of the new format gives identical settings", !strcmp(before, after), "\n  before %s\n  after  %s", before, after);
    free(before); free(after);
    printf("  stored after the first save: %.160s...\n", host_nvs_text("cfg"));

    // older firmware that was never set up: no wallet, everything else kept
    char *empty = slurp(fx, "old-config-empty.json");
    host_nvs_put("cfg", empty);
    config_init();
    config_snapshot(&c);
    CHECK("upgrade, no wallet: empty list", c.nsources == 0 && c.next_source_id == 1, "nsources=%d next=%d", c.nsources, c.next_source_id);
    CHECK("upgrade, no wallet: other settings kept", !strcmp(c.face, "goal"), "face=%s", c.face);

    // older firmware holding a Liquid descriptor it could not use (its page saved it anyway)
    char *liq = slurp(fx, "old-config-liquid.json");
    host_nvs_put("cfg", liq);
    config_init();
    config_snapshot(&c);
    CHECK("upgrade, Liquid text: kept and recognised as Liquid", c.nsources == 1 && !strcmp(c.sources[0].kind, "liquid") &&
          !strcmp(c.sources[0].label, "Liquid savings") && !strcmp(c.sources[0].text, ELIP150), "kind=%s label=%s", c.sources[0].kind, c.sources[0].label);

    // text no kind matches, from older firmware: kept as a descriptor (it shows its error), not dropped
    host_nvs_put("cfg", "{\"wallet\":{\"label\":\"Odd\",\"descriptor\":\"not a wallet at all\",\"script_type\":\"tr\",\"gap_limit\":25}}");
    config_init();
    config_snapshot(&c);
    CHECK("upgrade, unusable text: kept", c.nsources == 1 && !strcmp(c.sources[0].kind, "btc-desc") && !strcmp(c.sources[0].text, "notawalletatall") &&
          !strcmp(c.sources[0].script_type, "tr") && c.gap_limit == 25, "n=%d kind=%s text=%s", c.nsources, c.sources[0].kind, c.sources[0].text);

    // a stored list with a repeated or missing id gets fresh ids, never two the same
    host_nvs_put("cfg", "{\"sources\":[{\"id\":3,\"kind\":\"btc-addr\",\"label\":\"A\",\"text\":\"1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA\"},"
                        "{\"id\":3,\"kind\":\"btc-addr\",\"label\":\"B\",\"text\":\"37VucYSaXLCAsxYyAPfbSi9eh4iEcbShgf\"},"
                        "{\"kind\":\"liquid\",\"label\":\"C\",\"text\":\"" "ct(x,y)" "\"}],\"next_source_id\":2}");
    config_init();
    config_snapshot(&c);
    CHECK("stored ids repaired", c.nsources == 3 && c.sources[0].id == 3 && c.sources[1].id == 4 && c.sources[2].id == 5 && c.next_source_id == 6,
          "ids %d %d %d next %d", c.sources[0].id, c.sources[1].id, c.sources[2].id, c.next_source_id);

    /* ===== upgrade: settings stored by 0.2.0 (wallet list, no Liquid node section) ===== */
    char *v020 = slurp(fx, "v020-config.json");
    host_nvs_put("cfg", v020);
    config_init();
    config_snapshot(&c);
    cJSON *vo = cJSON_Parse(v020);
    CHECK("0.2.0 settings: the list, its order and ids kept", c.nsources == 3 && c.sources[0].id == 2 && c.sources[1].id == 1 && c.sources[2].id == 3 &&
          !strcmp(c.sources[2].kind, "liquid") && c.next_source_id == 4, "n=%d ids %d %d %d next %d", c.nsources, c.sources[0].id, c.sources[1].id, c.sources[2].id, c.next_source_id);
    const cJSON *vs;
    int vi = 0, vbad = 0;
    cJSON_ArrayForEach(vs, cJSON_GetObjectItem(vo, "sources")) {
        const source_cfg_t *x = &c.sources[vi++];
        if (strcmp(x->text, cJSON_GetObjectItem(vs, "text")->valuestring) || strcmp(x->label, cJSON_GetObjectItem(vs, "label")->valuestring)) vbad++;
    }
    CHECK("0.2.0 settings: each source's text and name exact", vbad == 0 && vi == 3, "%d differ", vbad);
    api = config_to_json();
    compared = wrong = 0;
    for (int i = 0; i < 4; i++) {
        const cJSON *item;
        cJSON_ArrayForEach(item, cJSON_GetObjectItem(vo, secs[i])) {
            const char *k = item->string;
            if (!strcmp(secs[i], "wallet") && (!strcmp(k, "label") || !strcmp(k, "descriptor") || !strcmp(k, "script_type"))) continue;
            if (!strcmp(k, "orientation")) continue;          // landscape only since 0.4.2: the stored value is ignored
            bool same;
            if (!strcmp(k, "pass_hash")) same = !strcmp(c.pass_hash, item->valuestring);
            else if (!strcmp(k, "wifi_pass")) same = !strcmp(c.wifi_pass, item->valuestring);
            else same = cJSON_Compare(item, cJSON_GetObjectItem(cJSON_GetObjectItem(api, secs[i]), k), true);
            compared++;
            if (!same) { wrong++; printf("  differs after loading 0.2.0 settings: %s.%s\n", secs[i], k); }
        }
    }
    CHECK("0.2.0 settings: every other setting intact", wrong == 0 && compared >= 30, "%d of %d keys differ", wrong, compared);
    const cJSON *ljs = cJSON_GetObjectItem(api, "liquid");
    CHECK("0.2.0 settings: no Liquid node yet", ljs && !strcmp(cJSON_GetObjectItem(ljs, "url")->valuestring, "") && cJSON_IsFalse(cJSON_GetObjectItem(ljs, "has_rpc_pass")),
          "liquid section missing or set");
    CHECK("0.2.0 settings: the 0.4.0 price and battery settings and the 0.5.0 sleep settings at their defaults", price_defaults(api), "%s", "see display section");
    CHECK("0.2.0 settings saying portrait: loaded, the orientation ignored", !cJSON_GetObjectItem(cJSON_GetObjectItem(api, "display"), "orientation"), "orientation in /api/config");
    cJSON_Delete(api);

    /* ===== the Liquid node section ===== */
    CHECK("Liquid node: address trimmed, user and password saved", post("{\"liquid\":{\"url\":\" http://192.0.2.7:7041/ \",\"rpc_user\":\"piggy\",\"rpc_pass\":\"s3cret pass\"}}") &&
          !strcmp(c.liquid_url, "http://192.0.2.7:7041") && !strcmp(c.liquid_user, "piggy") && !strcmp(c.liquid_pass, "s3cret pass") && ch.sync, "%s url=[%s]", err, c.liquid_url);
    api = config_to_json();
    char *apitext = cJSON_PrintUnformatted(api);
    ljs = cJSON_GetObjectItem(api, "liquid");
    CHECK("Liquid node: the password is never in /api/config, only has_rpc_pass", !strstr(apitext, "s3cret") && !cJSON_GetObjectItem(ljs, "rpc_pass") &&
          cJSON_IsTrue(cJSON_GetObjectItem(ljs, "has_rpc_pass")), "%s", apitext);
    free(apitext);
    cJSON_Delete(api);
    sj = cJSON_Parse(host_nvs_text("cfg"));
    CHECK("Liquid node: the password is stored, and the 0.1.0 rollback copy is still written", !strcmp(cJSON_GetObjectItem(cJSON_GetObjectItem(sj, "liquid"), "rpc_pass")->valuestring, "s3cret pass") &&
          cJSON_IsString(cJSON_GetObjectItem(cJSON_GetObjectItem(sj, "wallet"), "descriptor")), "stored: %.200s", host_nvs_text("cfg"));
    cJSON_Delete(sj);
    before = api_text();
    config_init();
    after = api_text();
    config_snapshot(&c);
    CHECK("Liquid node: reload gives identical settings, password included", !strcmp(before, after) && !strcmp(c.liquid_pass, "s3cret pass"), "\n  %s\n  %s", before, after);
    free(before); free(after);
    CHECK("Liquid node: a request without the password keeps it", post("{\"liquid\":{\"rpc_user\":\"piggy2\"}}") && !strcmp(c.liquid_pass, "s3cret pass"), "pass=[%s]", c.liquid_pass);
    CHECK("Liquid node: other address forms refused", !post("{\"liquid\":{\"url\":\"192.0.2.7:7041\"}}") && strstr(err, "http://"), "err=%s", err);
    CHECK("Liquid node: an empty password removes it", post("{\"liquid\":{\"rpc_pass\":\"\"}}") && !c.liquid_pass[0], "pass=[%s]", c.liquid_pass);
    CHECK("Liquid node: only the node changed, nothing else", post("{\"liquid\":{\"url\":\"\"}}") && !c.liquid_url[0] && c.nsources == 3, "url=[%s]", c.liquid_url);

    /* ===== upgrade: settings stored by 0.3.1 (written by 0.3.1's own config.c) ===== */
    char *v031 = slurp(fx, "v031-config.json");
    host_nvs_put("cfg", v031);
    config_init();
    config_snapshot(&c);
    cJSON *wo = cJSON_Parse(v031);
    api = config_to_json();
    compared = wrong = 0;
    const char *secs5[] = { "wallet", "mempool", "liquid", "display", "device" };
    for (int i = 0; i < 5; i++) {
        const cJSON *item;
        cJSON_ArrayForEach(item, cJSON_GetObjectItem(wo, secs5[i])) {
            const char *k = item->string;
            if (!strcmp(secs5[i], "wallet") && (!strcmp(k, "label") || !strcmp(k, "descriptor") || !strcmp(k, "script_type"))) continue;
            if (!strcmp(k, "orientation")) continue;
            bool same;
            if (!strcmp(k, "pass_hash")) same = !strcmp(c.pass_hash, item->valuestring);
            else if (!strcmp(k, "wifi_pass")) same = !strcmp(c.wifi_pass, item->valuestring);
            else if (!strcmp(k, "rpc_pass")) same = !strcmp(c.liquid_pass, item->valuestring);
            else same = cJSON_Compare(item, cJSON_GetObjectItem(cJSON_GetObjectItem(api, secs5[i]), k), true);
            compared++;
            if (!same) { wrong++; printf("  differs after loading 0.3.1 settings: %s.%s\n", secs5[i], k); }
        }
    }
    CHECK("0.3.1 settings: every setting intact", wrong == 0 && compared >= 34, "%d of %d keys differ", wrong, compared);
    CHECK("0.3.1 settings: the list kept", c.nsources == 3 && c.sources[0].id == 2 && !strcmp(c.sources[0].kind, "liquid") && c.next_source_id == 4, "n=%d", c.nsources);
    CHECK("0.3.1 settings: the 0.4.0 price and battery settings and the 0.5.0 sleep settings at their defaults", price_defaults(api), "%s", "see display section");
    CHECK("0.3.1 settings: nothing written to flash just by loading", !strcmp(host_nvs_text("cfg"), v031), "the stored text changed at load");
    cJSON_Delete(api);
    cJSON_Delete(wo);

    /* ===== upgrade: settings stored by 0.4.2 (written by 0.4.2's own config.c: price strip, Price face, power battery) ===== */
    char *v042 = slurp(fx, "v042-config.json");
    host_nvs_put("cfg", v042);
    config_init();
    config_snapshot(&c);
    cJSON *wq = cJSON_Parse(v042);
    api = config_to_json();
    compared = wrong = 0;
    for (int i = 0; i < 5; i++) {
        const cJSON *item;
        cJSON_ArrayForEach(item, cJSON_GetObjectItem(wq, secs5[i])) {
            const char *k = item->string;
            if (!strcmp(secs5[i], "wallet") && (!strcmp(k, "label") || !strcmp(k, "descriptor") || !strcmp(k, "script_type"))) continue;
            if (!strcmp(k, "face_040")) continue;                 // checked below
            bool same;
            if (!strcmp(k, "pass_hash")) same = !strcmp(c.pass_hash, item->valuestring);
            else if (!strcmp(k, "wifi_pass")) same = !strcmp(c.wifi_pass, item->valuestring);
            else if (!strcmp(k, "rpc_pass")) same = !strcmp(c.liquid_pass, item->valuestring);
            else if (!strcmp(k, "face")) same = !strcmp(c.face, "price");   // stored as balance for older firmware
            else same = cJSON_Compare(item, cJSON_GetObjectItem(cJSON_GetObjectItem(api, secs5[i]), k), true);
            compared++;
            if (!same) { wrong++; printf("  differs after loading 0.4.2 settings: %s.%s\n", secs5[i], k); }
        }
    }
    CHECK("0.4.2 settings: every setting intact, the Price face and the price strip included", wrong == 0 && compared >= 38 && !strcmp(c.face, "price") &&
          !strcmp(c.price_where, "strip"), "%d of %d keys differ", wrong, compared);
    CHECK("0.4.2 settings: sleeping between refreshes off, hourly on battery", !c.sleep && c.battery_minutes == 60 && !strcmp(c.power, "battery"), "sleep=%d", c.sleep);
    CHECK("0.4.2 settings: nothing written to flash just by loading", !strcmp(host_nvs_text("cfg"), v042), "the stored text changed at load");
    cJSON_Delete(api);
    cJSON_Delete(wq);
    host_nvs_put("cfg", v031);                                    // the tests below start from the 0.3.1 settings
    config_init();
    config_snapshot(&c);

    /* ===== 0.5.0: sleeping between refreshes on battery ===== */
    CHECK("sleep: off by default after every older version (checked above with the price defaults)", !c.sleep && c.battery_minutes == 60, "sleep=%d min=%d", c.sleep, c.battery_minutes);
    CHECK("sleep: turned on with a 2 hour interval, one field at a time", post("{\"device\":{\"sleep\":true}}") && c.sleep && c.battery_minutes == 60 &&
          post("{\"device\":{\"battery_minutes\":120}}") && c.battery_minutes == 120 && c.sleep, "%s", err);
    CHECK("sleep: nothing for the sync to redo", !ch.sync, "sync=%d", ch.sync);
    CHECK("sleep: other intervals refused, nothing changed", !post("{\"device\":{\"battery_minutes\":45}}") && strstr(err, "15, 30, 60") &&
          !post("{\"device\":{\"battery_minutes\":60.5}}") && c.battery_minutes == 120, "err=%s", err);
    sj = cJSON_Parse(host_nvs_text("cfg"));
    CHECK("sleep: stored as device.sleep and device.battery_minutes", cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(sj, "device"), "sleep")) &&
          cJSON_GetObjectItem(cJSON_GetObjectItem(sj, "device"), "battery_minutes")->valueint == 120, "%s", host_nvs_text("cfg"));
    cJSON_Delete(sj);
    config_init();
    config_snapshot(&c);
    CHECK("sleep: reload keeps them", c.sleep && c.battery_minutes == 120, "sleep=%d min=%d", c.sleep, c.battery_minutes);
    CHECK("sleep: back off", post("{\"device\":{\"sleep\":false,\"battery_minutes\":60}}") && !c.sleep && c.battery_minutes == 60, "%s", err);

    /* ===== 0.4.2: landscape only. An old page that still sends display.orientation is not refused ===== */
    CHECK("orientation from an old page: accepted and ignored, the rest applied", post("{\"display\":{\"orientation\":\"portrait\",\"face\":\"deposit\"}}") && !strcmp(c.face, "deposit"), "%s", err);
    CHECK("orientation with any value: accepted and ignored", post("{\"display\":{\"orientation\":\"sideways\"}}") && post("{\"display\":{\"orientation\":7}}"), "%s", err);
    char *shown = api_text();
    CHECK("orientation is neither stored nor shown", !strstr(host_nvs_text("cfg"), "orientation") && !strstr(shown, "orientation"), "%s", host_nvs_text("cfg"));
    free(shown);

    /* ===== 0.4.0: the price and battery settings ===== */
    CHECK("price: each setting saves on its own", post("{\"display\":{\"price_show\":\"both\"}}") && !strcmp(c.price_show, "both") && !strcmp(c.price_where, "footer") &&
          post("{\"display\":{\"price_where\":\"strip\"}}") && !strcmp(c.price_where, "strip") && !strcmp(c.price_show, "both") &&
          post("{\"display\":{\"price_in\":\"same\"}}") && !strcmp(c.price_in, "same") &&
          post("{\"display\":{\"battery\":\"percent\"}}") && !strcmp(c.battery, "percent") && !strcmp(c.price_where, "strip"), "%s", err);
    bool sync_off = (post("{\"display\":{\"price_show\":\"off\"}}"), ch.sync), sync_on = (post("{\"display\":{\"price_show\":\"both\"}}"), ch.sync);
    CHECK("price: fiat is on, so turning the price off or on needs no new price lookup", !sync_off && !sync_on && !strcmp(c.price_show, "both"), "sync %d %d", sync_off, sync_on);
    CHECK("price: unknown values refused, nothing changed", !post("{\"display\":{\"price_show\":\"lots\"}}") && strstr(err, "price_show") &&
          !post("{\"display\":{\"price_where\":\"middle\"}}") && !post("{\"display\":{\"price_in\":\"EUR\"}}") &&
          !post("{\"display\":{\"battery\":\"on\"}}") && !strcmp(c.price_show, "both") && !strcmp(c.price_where, "strip") && !strcmp(c.price_in, "same") && !strcmp(c.battery, "percent"),
          "err=%s", err);
    sj = cJSON_Parse(host_nvs_text("cfg"));
    const cJSON *sd = cJSON_GetObjectItem(sj, "display");
    CHECK("price: stored as display.price_show / price_in / price_where / battery", !strcmp(cJSON_GetObjectItem(sd, "price_show")->valuestring, "both") &&
          !strcmp(cJSON_GetObjectItem(sd, "price_in")->valuestring, "same") && !strcmp(cJSON_GetObjectItem(sd, "price_where")->valuestring, "strip") &&
          !strcmp(cJSON_GetObjectItem(sd, "battery")->valuestring, "percent"), "%s", host_nvs_text("cfg"));
    cJSON_Delete(sj);
    // the Price face: stored so that older firmware still loads everything (it refuses faces it does not know)
    CHECK("Price face: saved", post("{\"display\":{\"face\":\"price\"}}") && !strcmp(c.face, "price"), "%s", err);
    sj = cJSON_Parse(host_nvs_text("cfg"));
    sd = cJSON_GetObjectItem(sj, "display");
    CHECK("Price face: stored as face \"balance\" for older firmware, with face_040 \"price\"", !strcmp(cJSON_GetObjectItem(sd, "face")->valuestring, "balance") &&
          !strcmp(cJSON_GetObjectItem(sd, "face_040")->valuestring, "price"), "%s", host_nvs_text("cfg"));
    cJSON_Delete(sj);
    api = config_to_json();
    CHECK("Price face: /api/config says price, without face_040", !strcmp(cJSON_GetObjectItem(cJSON_GetObjectItem(api, "display"), "face")->valuestring, "price") &&
          !cJSON_GetObjectItem(cJSON_GetObjectItem(api, "display"), "face_040"), "face");
    cJSON_Delete(api);
    before = api_text();
    config_init();
    after = api_text();
    config_snapshot(&c);
    CHECK("price: reload gives identical settings, Price face included", !strcmp(before, after) && !strcmp(c.face, "price"), "\n  %s\n  %s", before, after);
    free(before); free(after);
    CHECK("Price face: a page cannot set face_040", post("{\"display\":{\"face\":\"goal\",\"face_040\":\"price\"}}") && !strcmp(c.face, "goal"), "face=%s", c.face);
    CHECK("Price face: the KEY button's path saves it the same way", (config_set_face("price"), config_snapshot(&c), !strcmp(c.face, "price")) &&
          strstr(host_nvs_text("cfg"), "\"face\":\"balance\"") && strstr(host_nvs_text("cfg"), "\"face_040\":\"price\""), "%s", host_nvs_text("cfg"));
    // with fiat off, the price is looked up only while something shows it: such a change asks the sync to look
    CHECK("wants price: fiat on", config_wants_price(&c), "no");
    CHECK("fiat off, Price face: still wants the price", post("{\"mempool\":{\"fiat\":\"off\"},\"display\":{\"price_show\":\"off\"}}") && config_wants_price(&c), "no");
    CHECK("fiat off, Balance face (it shows the price): still wants it", post("{\"display\":{\"face\":\"balance\"}}") && config_wants_price(&c) && !ch.sync, "sync=%d", ch.sync);
    CHECK("fiat off, another face, price off: no price wanted, and the sync was told", post("{\"display\":{\"face\":\"goal\"}}") && !config_wants_price(&c) && ch.sync, "sync=%d", ch.sync);
    CHECK("fiat off, price turned on: wanted again, and the sync was told", post("{\"display\":{\"price_show\":\"sats\"}}") && config_wants_price(&c) && ch.sync, "sync=%d", ch.sync);
    CHECK("fiat off, placement changed: nothing for the sync", post("{\"display\":{\"price_where\":\"header\"}}") && !ch.sync, "sync=%d", ch.sync);
    CHECK("battery setting: nothing for the sync", post("{\"display\":{\"battery\":\"off\"}}") && !ch.sync && !strcmp(c.battery, "off"), "sync=%d", ch.sync);

    /* ===== source operations ===== */
    nvs_flash_erase();
    config_init();
    config_snapshot(&c);
    CHECK("fresh device: no sources", c.nsources == 0, "n=%d", c.nsources);
    uint32_t g0 = config_generation();
    CHECK("add descriptor", post("{\"source_add\":{\"text\":\"%s\"}}", BIP84) && ch.added_id == 1 && ch.sync, "%s", err);
    CHECK("  kind and default label", !strcmp(src(1)->kind, "btc-desc") && !strcmp(src(1)->label, "Wallet"), "kind=%s label=%s", src(1)->kind, src(1)->label);
    CHECK("add single address", post("{\"source_add\":{\"label\":\"  Spending  \",\"text\":\"bitcoin:1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA?amount=1\"}}") && ch.added_id == 2, "%s", err);
    CHECK("  kind, trimmed label, bare address stored", !strcmp(src(2)->kind, "btc-addr") && !strcmp(src(2)->label, "Spending") &&
          !strcmp(src(2)->text, "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA"), "kind=%s label=[%s] text=%s", src(2)->kind, src(2)->label, src(2)->text);
    CHECK("add a single-key Liquid descriptor: refused with the Liquid core's reason", !post("{\"source_add\":{\"text\":\"%s\"}}", ELIP150) && strstr(err, "covers one address"), "%s", err);
    CHECK("add Liquid wallet", post("{\"source_add\":{\"text\":\"%s\"}}", LIQUID_RANGED) && ch.added_id == 3 && !strcmp(src(3)->kind, "liquid") &&
          !strcmp(src(3)->label, "Liquid"), "%s", err);
    uint32_t g1 = config_generation();
    CHECK("add junk: refused with the reason", !post("{\"source_add\":{\"label\":\"x\",\"text\":\"hello\"}}") && !ch.conflict && strstr(err, "not a wallet descriptor") &&
          c.nsources == 3 && config_generation() == g1, "err=%s n=%d", err, c.nsources);
    CHECK("add address with a typo: refused", !post("{\"source_add\":{\"text\":\"1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabB\"}}") && strstr(err, "built-in check"), "err=%s", err);
    CHECK("add without text: refused", !post("{\"source_add\":{\"label\":\"x\"}}") && c.nsources == 3, "err=%s", err);
    CHECK("generation moved once per saved change", g1 == g0 + 3, "g0=%u g1=%u", g0, g1);

    CHECK("rename only", post("{\"source_update\":{\"id\":2,\"label\":\"Pocket\"}}") && !ch.sync && !strcmp(src(2)->label, "Pocket") &&
          !strcmp(src(2)->text, "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA"), "err=%s sync=%d", err, ch.sync);
    CHECK("change text: scanned again", post("{\"source_update\":{\"id\":2,\"text\":\"37VucYSaXLCAsxYyAPfbSi9eh4iEcbShgf\"}}") && ch.sync &&
          !strcmp(src(2)->kind, "btc-addr") && !strcmp(src(2)->label, "Pocket"), "err=%s", err);
    CHECK("change text to a descriptor: kind follows the text", post("{\"source_update\":{\"id\":2,\"text\":\"%s\"}}", BIP86) && !strcmp(src(2)->kind, "btc-desc"),
          "kind=%s", src(2)->kind);
    CHECK("change text to junk: refused, old text kept", !post("{\"source_update\":{\"id\":2,\"text\":\"zzz\"}}") && !strcmp(src(2)->text, BIP86), "err=%s", err);
    CHECK("bad address type: refused", !post("{\"source_update\":{\"id\":1,\"script_type\":\"p2xx\"}}"), "accepted");

    CHECK("reorder", post("{\"source_order\":[3,1,2]}") && order_is(3, 1, 2) && !ch.sync, "err=%s", err);
    CHECK("reorder from a stale list (one missing): refused as a conflict", !post("{\"source_order\":[1,2]}") && ch.conflict && order_is(3, 1, 2), "err=%s", err);
    CHECK("reorder with an unknown id: conflict", !post("{\"source_order\":[1,2,9]}") && ch.conflict && order_is(3, 1, 2), "err=%s", err);
    CHECK("reorder with a repeated id: conflict", !post("{\"source_order\":[1,1,2]}") && ch.conflict, "err=%s", err);

    CHECK("remove", post("{\"source_remove\":3}") && order_is(1, 2, 0) && ch.sync, "err=%s", err);
    CHECK("remove again: fine, nothing to do", post("{\"source_remove\":{\"id\":3}}") && order_is(1, 2, 0), "err=%s", err);
    CHECK("update a removed source: conflict", !post("{\"source_update\":{\"id\":3,\"label\":\"x\"}}") && ch.conflict && strstr(err, "no longer on the device"), "err=%s", err);
    CHECK("ids are not reused", post("{\"source_add\":{\"text\":\"bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu\"}}") && ch.added_id == 4, "id=%d", ch.added_id);
    post("{\"source_add\":{\"text\":\"tb1qw508d6qejxtdg4y5r3zarvary0c5xw7kxpjzsx\"}}");
    post("{\"source_add\":{\"text\":\"%s\"}}", LIQUID_RANGED);
    CHECK("six sources", post("{\"source_add\":{\"text\":\"16L5yRNPTuciSgXGHqYwn9N6NeoKqopAu\"}}") && c.nsources == 6, "n=%d err=%s", c.nsources, err);
    CHECK("a seventh: refused", !post("{\"source_add\":{\"text\":\"31nM1WuowNDzocNxPPW9NQWJEtwWpjfcLj\"}}") && c.nsources == 6 && strstr(err, "already 6"), "err=%s", err);

    /* ===== writes that could overwrite newer changes are refused ===== */
    CHECK("whole list: refused", !post("{\"sources\":[{\"id\":1,\"text\":\"%s\"}]}", BIP84) && ch.conflict && c.nsources == 6, "err=%s", err);
    CHECK("old page's wallet.descriptor: refused", !post("{\"wallet\":{\"descriptor\":\"%s\"}}", BIP84) && ch.conflict && strstr(err, "Reload"), "err=%s", err);
    CHECK("old page's wallet.label: refused", !post("{\"wallet\":{\"label\":\"x\",\"gap_limit\":30}}") && ch.conflict && c.gap_limit == 20, "err=%s gap=%d", err, c.gap_limit);
    CHECK("a conflict changes nothing else in the request", !post("{\"display\":{\"face\":\"goal\"},\"source_order\":[1]}") && strcmp(c.face, "goal") != 0, "face=%s", c.face);
    CHECK("global wallet settings still save", post("{\"wallet\":{\"gap_limit\":25,\"goal_enabled\":true}}") && c.gap_limit == 25 && ch.sync, "err=%s", err);
    CHECK("goal alone does not rescan", post("{\"wallet\":{\"goal_sats\":2000000}}") && !ch.sync, "sync=%d", ch.sync);

    // Two pages. Page A loaded the list [1,2,4,5,6,7]; page B then removes 1 and adds 8.
    CHECK("page B removes 1", post("{\"source_remove\":1}"), "%s", err);
    CHECK("page B adds a source", post("{\"source_add\":{\"text\":\"bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr\"}}") && ch.added_id == 8, "%s", err);
    CHECK("stale page A: reorder refused", !post("{\"source_order\":[2,1,4,5,6,7]}") && ch.conflict, "err=%s", err);
    CHECK("stale page A: edit of the removed source refused (not re-created)", !post("{\"source_update\":{\"id\":1,\"label\":\"x\"}}") && ch.conflict && !src(1), "err=%s", err);
    CHECK("stale page A: rename of a source still there works", post("{\"source_update\":{\"id\":2,\"label\":\"Renamed on A\"}}"), "%s", err);
    CHECK("  and page B's changes survive it", src(8) && !src(1) && c.nsources == 6 && !strcmp(src(2)->label, "Renamed on A"), "n=%d", c.nsources);

    // labels: trimmed, cut at a character boundary
    post("{\"source_update\":{\"id\":2,\"label\":\"%s\"}}", "Ünïcödé label that is far too long for the panel");
    CHECK("long label cut cleanly", strlen(src(2)->label) <= 31 && ((unsigned char)src(2)->label[strlen(src(2)->label) - 1] & 0xC0) != 0xC0, "label=%s", src(2)->label);
    return SUMMARY("config");
}
