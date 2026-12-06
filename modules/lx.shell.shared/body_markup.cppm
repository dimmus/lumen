module;

// The notification-spec's body-markup subset (`:body_markup`): `<b> <i> <u> <a href> <img
// src alt> <br/>`, the entities, and the URL schemes a link may open — with the parsed
// text's styled spans. The shell's notification bodies and views use it, and so does the
// panel's tray (a StatusNotifierItem's ToolTip text is the same markup); what both UI
// processes share lives here (ADR-014 §1.3/§5.1), which is why it left lx.shell:notifications
// with the tray's move to the panel (§5.1). Bounded: 8 KiB of input, 64 spans, 16 links.

import lx.text;

export module lx.shell.shared:body_markup;

import std;

export namespace lx::shell {

/// The body as text with styled spans. Span tags: 0 plain; 1 + n: link n (`links[n]`).
struct rich_text {
    std::string text;
    std::vector<lx::text::text_span> spans;
    /// Hyperlinks (http, https, mailto only; any other scheme is shown as plain text).
    std::vector<std::string> links;
};

/// Parses the markup subset: `<b>`, `<i>`, `<u>`, `<a href="…">`, `<img src="…" alt="…"/>`
/// (its alt text), `<br/>` (a line break), the entities &amp; &lt; &gt; &quot; &apos; and
/// numeric ones. Anything else is shown as the text it is (an unknown tag included); a tag
/// left open is closed at the end, a stray closing tag dropped.
void parse_body_markup(std::string_view markup, rich_text& out);
/// The markup's text without tags (a tooltip, a log line).
[[nodiscard]] std::string markup_to_plain(std::string_view markup);
/// Whether `url` may be opened from a notification: http, https or mailto.
[[nodiscard]] bool link_allowed(std::string_view url);

} // namespace lx::shell

namespace {

constexpr std::size_t k_max_markup = 8192;
constexpr unsigned k_max_spans = 64;
constexpr unsigned k_max_links = 16;

[[nodiscard]] char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
}

[[nodiscard]] bool starts_with_nocase(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size())
        return false;
    for (std::size_t i = 0; i < prefix.size(); ++i)
        if (lower(s[i]) != prefix[i])
            return false;
    return true;
}

void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        cp = 0xFFFD;
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

/// Decodes the entity at `s[i]` ('&'): appends it and advances `i` past ';'. False (nothing
/// consumed) when it is not one: the '&' is then text.
bool decode_entity(std::string_view s, std::size_t& i, std::string& out) {
    const std::size_t semi = s.find(';', i + 1);
    if (semi == std::string_view::npos || semi - i > 10)
        return false;
    const std::string_view name = s.substr(i + 1, semi - i - 1);
    if (name == "amp")
        out += '&';
    else if (name == "lt")
        out += '<';
    else if (name == "gt")
        out += '>';
    else if (name == "quot")
        out += '"';
    else if (name == "apos")
        out += '\'';
    else if (name.size() >= 2 && name[0] == '#') {
        std::uint32_t cp = 0;
        const bool hex = name[1] == 'x' || name[1] == 'X';
        const std::string_view digits = name.substr(hex ? 2 : 1);
        if (digits.empty())
            return false;
        for (const char c : digits) {
            unsigned v = 0;
            if (c >= '0' && c <= '9')
                v = static_cast<unsigned>(c - '0');
            else if (hex && lower(c) >= 'a' && lower(c) <= 'f')
                v = static_cast<unsigned>(lower(c) - 'a' + 10);
            else
                return false;
            cp = cp * (hex ? 16u : 10u) + v;
            if (cp > 0x10FFFF)
                return false;
        }
        append_utf8(out, cp);
    } else {
        return false;
    }
    i = semi + 1;
    return true;
}

std::string decode_text(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '&' && decode_entity(s, i, out))
            continue;
        out += s[i++];
    }
    return out;
}

/// The value of attribute `name` in a tag's attribute text, entities decoded.
std::optional<std::string> attribute(std::string_view attrs, std::string_view name) {
    std::size_t i = 0;
    while (i < attrs.size()) {
        while (i < attrs.size() && (attrs[i] == ' ' || attrs[i] == '\t' || attrs[i] == '\n'))
            ++i;
        const std::size_t k = i;
        while (i < attrs.size() && attrs[i] != '=' && attrs[i] != ' ' && attrs[i] != '/')
            ++i;
        const std::string_view key = attrs.substr(k, i - k);
        if (key.empty()) {
            ++i;
            continue;
        }
        if (i >= attrs.size() || attrs[i] != '=')
            continue; // a bare attribute
        ++i;
        std::string_view value;
        if (i < attrs.size() && (attrs[i] == '"' || attrs[i] == '\'')) {
            const char q = attrs[i++];
            const std::size_t end = attrs.find(q, i);
            const std::size_t stop = end == std::string_view::npos ? attrs.size() : end;
            value = attrs.substr(i, stop - i);
            i = stop + 1;
        } else {
            const std::size_t v = i;
            while (i < attrs.size() && attrs[i] != ' ' && attrs[i] != '/')
                ++i;
            value = attrs.substr(v, i - v);
        }
        bool same = key.size() == name.size();
        for (std::size_t j = 0; same && j < key.size(); ++j)
            same = lower(key[j]) == name[j];
        if (same)
            return decode_text(value);
    }
    return std::nullopt;
}

} // namespace

// ── The parse (verbatim from lx.shell:notifications, the tray having moved) ──────────

bool lx::shell::link_allowed(std::string_view url) {
    return starts_with_nocase(url, "http://") || starts_with_nocase(url, "https://") ||
           starts_with_nocase(url, "mailto:");
}

void lx::shell::parse_body_markup(std::string_view in, rich_text& out) {
    out.text.clear();
    out.spans.clear();
    out.links.clear();
    if (in.size() > k_max_markup)
        in = in.substr(0, k_max_markup);
    struct open_tag {
        char tag; // 'b', 'i', 'u', 'a'
        int link; // 'a': its link (-1: not a link)
    };
    std::vector<open_tag> stack;
    std::size_t seg = 0;
    // The style of the text appended since `seg`, flushed into a span when it changes.
    const auto style_of = [&](bool& b, bool& it, bool& u, int& link) {
        b = it = u = false;
        link = -1;
        for (const open_tag& t : stack) {
            b = b || t.tag == 'b';
            it = it || t.tag == 'i';
            u = u || t.tag == 'u';
            if (t.tag == 'a' && t.link >= 0)
                link = t.link;
        }
    };
    const auto flush = [&] {
        if (out.text.size() > seg) {
            bool b, it, u;
            int link;
            style_of(b, it, u, link);
            if ((b || it || u || link >= 0) && out.spans.size() < k_max_spans) {
                lx::text::text_span s{};
                s.begin = static_cast<std::uint32_t>(seg);
                s.end = static_cast<std::uint32_t>(out.text.size());
                s.weight = b ? lx::text::weight::bold : lx::text::weight::normal;
                s.style = it ? lx::text::style::italic : lx::text::style::normal;
                s.underline = u || link >= 0;
                s.tag = static_cast<std::uint16_t>(link >= 0 ? 1 + link : 0);
                out.spans.push_back(s);
            }
        }
        seg = out.text.size();
    };
    std::size_t i = 0;
    while (i < in.size()) {
        const char c = in[i];
        if (c == '&') {
            if (!decode_entity(in, i, out.text))
                out.text += in[i++];
            continue;
        }
        if (c != '<') {
            out.text += c;
            ++i;
            continue;
        }
        const std::size_t close = in.find('>', i + 1);
        if (close == std::string_view::npos) {
            out.text += in.substr(i);
            break;
        }
        std::string_view body = in.substr(i + 1, close - i - 1);
        const bool closing = !body.empty() && body.front() == '/';
        if (closing)
            body.remove_prefix(1);
        bool self_closing = false;
        if (!body.empty() && body.back() == '/') {
            self_closing = true;
            body.remove_suffix(1);
        }
        std::size_t n = 0;
        while (n < body.size() &&
               ((body[n] >= 'a' && body[n] <= 'z') || (body[n] >= 'A' && body[n] <= 'Z')))
            ++n;
        std::string name;
        for (std::size_t k = 0; k < n; ++k)
            name += lower(body[k]);
        const std::string_view attrs = body.substr(n);
        const bool known = name == "b" || name == "i" || name == "u" || name == "a" ||
                           name == "img" || name == "br";
        if (!known || (n < body.size() && body[n] != ' ' && body[n] != '\t' && body[n] != '\n')) {
            // Not markup this server knows: shown as the text it is.
            out.text += in.substr(i, close - i + 1);
            i = close + 1;
            continue;
        }
        i = close + 1;
        if (name == "br") {
            out.text += '\n';
            continue;
        }
        if (name == "img") {
            // Inline images are not drawn (no body-images): their alt text stands in.
            if (!closing)
                if (auto alt = attribute(attrs, "alt"); alt && !alt->empty())
                    out.text += *alt;
            continue;
        }
        const char tag = name[0];
        if (closing) {
            // The innermost open tag of that kind closes, and any opened inside it.
            for (std::size_t k = stack.size(); k-- > 0;) {
                if (stack[k].tag != tag)
                    continue;
                flush();
                stack.resize(k);
                break;
            }
            continue; // a stray closing tag is dropped
        }
        if (self_closing)
            continue;
        flush();
        open_tag t{tag, -1};
        if (tag == 'a') {
            if (auto href = attribute(attrs, "href");
                href && link_allowed(*href) && out.links.size() < k_max_links) {
                t.link = static_cast<int>(out.links.size());
                out.links.push_back(*href);
            }
        }
        if (stack.size() < 16)
            stack.push_back(t);
    }
    flush(); // tags left open close here
}

std::string lx::shell::markup_to_plain(std::string_view markup) {
    rich_text t;
    parse_body_markup(markup, t);
    return std::move(t.text);
}
