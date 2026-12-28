module;

// The source chooser's input (design-app-compat-capture E.2): xdg-desktop-portal-wlr runs
// `xdg-desktop-portal-lumen --choose` as its dmenu-type chooser (chooser_type=dmenu) and
// writes one line per source on its stdin — "Monitor: NAME DESCRIPTION" for each output,
// then "Window: TITLE (IDENTIFIER)" for each toplevel of ext-foreign-toplevel-list — and
// expects the chosen line, verbatim, on stdout (nothing, or exit status 1, declines).
// Parsing only decides how a line is shown; what goes back is always the line itself.

// Bodies of `:chooser` (the parsing; the list itself is the overlay's).

export module lx.portal:chooser;

import std;

export namespace lx::portal {

struct chooser_entry {
    enum class kind : unsigned char { monitor, window, other };
    kind type = kind::other;
    std::string line;   // returned verbatim
    std::string title;  // shown first: the output's name, the window's title
    std::string detail; // shown dimmed: the output's description, the window's identifier
};

[[nodiscard]] chooser_entry parse_chooser_line(std::string_view line);

/// Every non-empty line of `text` (a trailing '\r' dropped), at most `max` of them.
[[nodiscard]] std::vector<chooser_entry> parse_chooser_input(std::string_view text,
                                                             std::size_t max = 64);

} // namespace lx::portal

namespace lx::portal {

chooser_entry parse_chooser_line(std::string_view line) {
    chooser_entry e;
    e.line.assign(line);
    constexpr std::string_view k_monitor = "Monitor: ";
    constexpr std::string_view k_window = "Window: ";
    if (line.starts_with(k_monitor)) {
        e.type = chooser_entry::kind::monitor;
        std::string_view rest = line.substr(k_monitor.size());
        const std::size_t sp = rest.find(' ');
        e.title.assign(rest.substr(0, sp));
        if (sp != std::string_view::npos)
            e.detail.assign(rest.substr(sp + 1));
        return e;
    }
    if (line.starts_with(k_window)) {
        e.type = chooser_entry::kind::window;
        std::string_view rest = line.substr(k_window.size());
        // The identifier is the last parenthesised word; a title may hold parentheses too.
        const std::size_t open = rest.rfind(" (");
        if (open != std::string_view::npos && rest.ends_with(")")) {
            e.title.assign(rest.substr(0, open));
            e.detail.assign(rest.substr(open + 2, rest.size() - open - 3));
        } else {
            e.title.assign(rest);
        }
        if (e.title.empty())
            e.title = "Untitled window";
        return e;
    }
    e.title.assign(line);
    return e;
}

std::vector<chooser_entry> parse_chooser_input(std::string_view text, std::size_t max) {
    std::vector<chooser_entry> out;
    while (!text.empty() && out.size() < max) {
        const std::size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (!line.empty())
            out.push_back(parse_chooser_line(line));
    }
    return out;
}

} // namespace lx::portal
