// The [panel] item switches (ADR-014 4.2): the seven booleans — apps, workspaces, tasks,
// clock, tray, bell, logout — in lx.config's schema. Round trip: their descriptors (kind,
// owner, live reload), the defaults (all on, as the deploy file documents), false parsing
// into the snapshot and formatting back, a bad value keeping its default with a diagnostic,
// a typo's suggestion — and the surface's bounds (the section holds exactly blur plus the
// seven; the capture indicator is deliberately not a key).
#include <stdio.h>
#include <string.h>

import std;
import lx.config;

namespace {

int g_failed = 0;
int g_ran = 0;

void check(bool ok, const char* what) {
    ++g_ran;
    std::printf("  %s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        ++g_failed;
}

namespace cfg = lx::config;

// ADR-014 4.2: the item switches, in the section beside blur. An item's name is also its
// key (ADR-014 3.1).
constexpr const char* k_items[] = {"apps", "workspaces", "tasks", "clock",
                                   "tray", "bell",       "logout"};

const cfg::key_desc* find_key(const char* name) {
    for (const auto& k : cfg::schema_keys())
        if (std::strcmp(k.section, "panel") == 0 && std::strcmp(k.key, name) == 0)
            return &k;
    return nullptr;
}

bool panel_section_has(const cfg::config_snapshot& c, const char* name) {
    const auto* k = find_key(name);
    if (!k)
        return false;
    char text[64];
    cfg::format_value(*k, c, text, sizeof(text));
    return std::strcmp(text, "true") == 0;
}

// ── The descriptors ──

void test_schema() {
    const cfg::key_desc* enable = find_key("enable");
    check(enable && enable->kind == cfg::value_kind::boolean &&
              enable->owner == cfg::key_owner::shell && enable->reload == cfg::reload_class::live,
          "enable is a live shell boolean");
    for (const char* item : k_items) {
        const cfg::key_desc* k = find_key(item);
        check(k && k->kind == cfg::value_kind::boolean && k->owner == cfg::key_owner::shell &&
                  k->reload == cfg::reload_class::live,
              "the key is a live shell boolean");
    }
    const cfg::key_desc* blur = find_key("blur");
    check(blur && blur->reload == cfg::reload_class::live, "blur keeps its row (live, as before)");
}

void test_defaults() {
    const cfg::config_snapshot d = cfg::default_config();
    check(d.panel.enable && d.panel.blur == false && d.panel.apps && d.panel.workspaces &&
              d.panel.tasks && d.panel.clock && d.panel.tray && d.panel.bell && d.panel.logout,
          "the defaults: enable on, blur off, every item on");
    check(panel_section_has(d, "enable"), "enable default formats as true");
    for (const char* item : k_items)
        check(panel_section_has(d, item), "the default formats as true");
}

// ── False parses, formats back ──

void test_false_parses() {
    cfg::config_snapshot c = cfg::default_config();
    cfg::diagnostics d{};
    cfg::config_text t{};
    (void)t.add_layer("/home/u/.config/lumen/config.toml",
                      "[panel]\nenable = false\napps = false\nworkspaces = false\ntasks = false\n"
                      "clock = false\ntray = false\nbell = false\nlogout = false\n");
    check(cfg::parse_config(t, c, d, nullptr) && d.empty(),
          "enable and all seven false: the file parses with no diagnostic");
    check(!c.panel.enable && !c.panel.apps && !c.panel.workspaces && !c.panel.tasks &&
              !c.panel.clock && !c.panel.tray && !c.panel.bell && !c.panel.logout,
          "enable and all seven false land in the snapshot");
    {
        const cfg::key_desc* enable = find_key("enable");
        char text[64]{};
        if (enable)
            cfg::format_value(*enable, c, text, sizeof(text));
        check(enable && std::strcmp(text, "false") == 0, "enable = false formats back as false");
    }
    for (const char* item : k_items) {
        const cfg::key_desc* k = find_key(item);
        char text[64];
        cfg::format_value(*k, c, text, sizeof(text));
        check(std::strcmp(text, "false") == 0, "the parsed value formats back as false");
    }
    check(c.panel.blur == false, "blur keeps its default beside them");
}

void test_mixed() {
    cfg::config_snapshot c = cfg::default_config();
    cfg::diagnostics d{};
    cfg::config_text t{};
    (void)t.add_layer("/home/u/.config/lumen/config.toml", "[panel]\nclock = false\n");
    check(cfg::parse_config(t, c, d, nullptr) && d.empty() && !c.panel.clock && c.panel.tray &&
              c.panel.apps && c.panel.logout,
          "one switch off leaves the rest on");
}

// ── Validation: a bad value keeps its default, a typo suggests ──

void test_validation() {
    cfg::config_snapshot c = cfg::default_config();
    cfg::diagnostics d{};
    cfg::config_text t{};
    (void)t.add_layer("/home/u/.config/lumen/config.toml", "[panel]\ntray = \"yes\"\n");
    check(cfg::parse_config(t, c, d, nullptr) && c.panel.tray && d.errors() == 1,
          "a non-boolean is refused; the default stays");
    for (const auto& x : d.items())
        check(std::strcmp(x.key, "panel.tray") == 0, "the diagnostic names panel.tray");

    cfg::config_snapshot c2 = cfg::default_config();
    cfg::diagnostics d2{};
    cfg::config_text t2{};
    (void)t2.add_layer("/home/u/.config/lumen/config.toml", "[panel]\nworkspacs = true\n");
    check(cfg::parse_config(t2, c2, d2, nullptr) && d2.warnings() == 1, "a typo warns");
    check(std::strstr(d2.items()[0].message, "did you mean workspaces?") != nullptr,
          "the suggestion names the item key");
}

// ── The surface's bounds ──

void test_section_exactly() {
    unsigned panel_keys = 0;
    bool all_known = true;
    for (const auto& k : cfg::schema_keys()) {
        if (std::strcmp(k.section, "panel") != 0)
            continue;
        ++panel_keys;
        const bool known = std::strcmp(k.key, "enable") == 0 || std::strcmp(k.key, "blur") == 0 ||
                           std::strcmp(k.key, "apps") == 0 ||
                           std::strcmp(k.key, "workspaces") == 0 ||
                           std::strcmp(k.key, "tasks") == 0 || std::strcmp(k.key, "clock") == 0 ||
                           std::strcmp(k.key, "tray") == 0 || std::strcmp(k.key, "bell") == 0 ||
                           std::strcmp(k.key, "logout") == 0;
        all_known = all_known && known;
    }
    check(panel_keys == 9 && all_known,
          "the section holds exactly enable, blur, and the seven items (the capture indicator is "
          "no key)");
}

// ── The documented file ──

void test_documented_file() {
    std::string text;
    const char* why = nullptr;
    bool missing = false;
    const bool read =
        cfg::read_file(LUMEN_SOURCE_DIR "/deploy/lumen/config.toml", text, why, missing);
    check(read, "deploy/lumen/config.toml reads");
    cfg::config_snapshot c = cfg::default_config();
    cfg::diagnostics d{};
    cfg::config_text t{};
    (void)t.add_layer("deploy/lumen/config.toml", text);
    check(cfg::parse_config(t, c, d, nullptr) && d.empty(),
          "the documented file parses with no diagnostic");
    const cfg::config_snapshot def = cfg::default_config();
    check(c.panel.enable == def.panel.enable && c.panel.blur == def.panel.blur &&
              c.panel.apps == def.panel.apps && c.panel.workspaces == def.panel.workspaces &&
              c.panel.tasks == def.panel.tasks && c.panel.clock == def.panel.clock &&
              c.panel.tray == def.panel.tray && c.panel.bell == def.panel.bell &&
              c.panel.logout == def.panel.logout,
          "its [panel] section is exactly the defaults");
}

} // namespace

int main() {
    std::printf("test_panel_config\n");
    test_schema();
    test_defaults();
    test_false_parses();
    test_mixed();
    test_validation();
    test_section_exactly();
    test_documented_file();
    std::printf("%d checks, %d failed\n", g_ran, g_failed);
    return g_failed == 0 ? 0 : 1;
}
