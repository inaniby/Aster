#include "manifest/xml.h"

#include <cctype>
#include <cstdint>

namespace aster::manifest::xml {
namespace {

struct Parser {
    const std::string& s;
    std::string what;
    size_t pos = 0;
    unsigned depth = 0;

    [[noreturn]] void fail(const std::string& msg) const {
        throw Error(what + ": " + msg + " (at byte " +
                    std::to_string(pos) + ")");
    }
    bool eof() const { return pos >= s.size(); }
    char peek(size_t off = 0) const {
        return pos + off < s.size() ? s[pos + off] : '\0';
    }
    bool startsWith(const char* lit) const {
        size_t n = 0;
        while (lit[n]) ++n;
        return s.compare(pos, n, lit) == 0;
    }
    void expect(char c, const char* context) {
        if (peek() != c)
            fail(std::string("expected '") + c + "' " + context);
        ++pos;
    }
    void skipWs() {
        while (!eof() && std::isspace(static_cast<unsigned char>(peek())))
            ++pos;
    }
    // Whitespace, comments, processing instructions, DOCTYPE.
    void skipMisc() {
        for (;;) {
            skipWs();
            if (startsWith("<!--")) {
                size_t end = s.find("-->", pos + 4);
                if (end == std::string::npos) fail("unterminated comment");
                pos = end + 3;
            } else if (startsWith("<?")) {
                size_t end = s.find("?>", pos + 2);
                if (end == std::string::npos)
                    fail("unterminated processing instruction");
                pos = end + 2;
            } else if (startsWith("<!DOCTYPE")) {
                // Skip to '>', stepping over an internal [ ... ] subset.
                size_t i = pos;
                int brackets = 0;
                while (i < s.size()) {
                    if (s[i] == '[') ++brackets;
                    else if (s[i] == ']') --brackets;
                    else if (s[i] == '>' && brackets <= 0) break;
                    ++i;
                }
                if (i >= s.size()) fail("unterminated DOCTYPE");
                pos = i + 1;
            } else {
                return;
            }
        }
    }
    static bool isNameStart(unsigned char c) {
        return std::isalpha(c) || c == '_' || c == ':' || c >= 0x80;
    }
    static bool isNameChar(unsigned char c) {
        return std::isalnum(c) || c == '_' || c == ':' || c == '-' ||
               c == '.' || c >= 0x80;
    }
    std::string parseName(const char* context) {
        if (!isNameStart(static_cast<unsigned char>(peek())))
            fail(std::string("expected a name ") + context);
        size_t begin = pos++;
        while (isNameChar(static_cast<unsigned char>(peek()))) ++pos;
        return s.substr(begin, pos - begin);
    }
    static void appendUtf8(std::string& out, uint32_t cp) {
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
    // At '&': decode one entity / character reference.
    void parseEntity(std::string& out) {
        size_t semi = s.find(';', pos);
        if (semi == std::string::npos || semi - pos > 12)
            fail("unterminated entity reference");
        std::string body = s.substr(pos + 1, semi - pos - 1);
        pos = semi + 1;
        if (body == "amp") out += '&';
        else if (body == "lt") out += '<';
        else if (body == "gt") out += '>';
        else if (body == "quot") out += '"';
        else if (body == "apos") out += '\'';
        else if (body.size() > 1 && body[0] == '#') {
            uint32_t cp = 0;
            try {
                size_t used = 0;
                if (body.size() > 2 && (body[1] == 'x' || body[1] == 'X'))
                    cp = static_cast<uint32_t>(
                        std::stoul(body.substr(2), &used, 16));
                else
                    cp = static_cast<uint32_t>(
                        std::stoul(body.substr(1), &used, 10));
                if (used != body.size() - (body[1] == 'x' || body[1] == 'X'
                                                ? 2 : 1))
                    fail("bad character reference '&" + body + ";'");
            } catch (const Error&) {
                throw;
            } catch (...) {
                fail("bad character reference '&" + body + ";'");
            }
            if (cp == 0 || cp > 0x10FFFF ||
                (cp >= 0xD800 && cp <= 0xDFFF))
                fail("character reference out of range '&" + body + ";'");
            appendUtf8(out, cp);
        } else {
            fail("unknown entity '&" + body + ";'");
        }
    }
    std::string parseAttrValue() {
        char quote = peek();
        if (quote != '"' && quote != '\'')
            fail("attribute value must be quoted");
        ++pos;
        std::string out;
        while (!eof() && peek() != quote) {
            if (peek() == '<') fail("'<' in attribute value");
            if (peek() == '&') parseEntity(out);
            else out += s[pos++];
        }
        expect(quote, "to close an attribute value");
        return out;
    }
    Node parseElement() {
        if (++depth > 256) fail("XML nested too deeply");
        expect('<', "to start an element");
        Node node;
        node.name = parseName("for an element");
        for (;;) {
            skipWs();
            if (startsWith("/>")) {
                pos += 2;
                --depth;
                return node;
            }
            if (peek() == '>') {
                ++pos;
                break;
            }
            std::string attr = parseName("for an attribute");
            skipWs();
            expect('=', "after an attribute name");
            skipWs();
            std::string value = parseAttrValue();
            for (const auto& kv : node.attributes)
                if (kv.first == attr)
                    fail("duplicate attribute '" + attr + "' on <" +
                         node.name + ">");
            node.attributes.emplace_back(attr, value);
        }
        std::string text;
        std::string segment;
        auto flushSegment = [&]() {
            if (!segment.empty()) {
                node.content.push_back({-1, segment});
                segment.clear();
            }
        };
        for (;;) {
            if (eof()) fail("unterminated element <" + node.name + ">");
            if (startsWith("</")) {
                pos += 2;
                std::string close = parseName("for a closing tag");
                skipWs();
                expect('>', "to close a closing tag");
                if (close != node.name)
                    fail("closing tag </" + close + "> does not match <" +
                         node.name + ">");
                break;
            }
            if (startsWith("<!--") || startsWith("<?")) {
                skipMisc();
                continue;
            }
            if (startsWith("<![CDATA[")) {
                size_t end = s.find("]]>", pos + 9);
                if (end == std::string::npos) fail("unterminated CDATA");
                text += s.substr(pos + 9, end - (pos + 9));
                segment += s.substr(pos + 9, end - (pos + 9));
                pos = end + 3;
                continue;
            }
            if (peek() == '<') {
                flushSegment();
                node.content.push_back(
                    {static_cast<int>(node.children.size()), ""});
                node.children.push_back(parseElement());
                continue;
            }
            if (peek() == '&') {
                size_t before = text.size();
                parseEntity(text);
                segment += text.substr(before);
                continue;
            }
            text += s[pos];
            segment += s[pos++];
        }
        flushSegment();
        bool onlyWs = true;
        for (char c : text)
            if (!std::isspace(static_cast<unsigned char>(c))) onlyWs = false;
        if (!onlyWs) node.text = text;
        --depth;
        return node;
    }
};

std::string escape(const std::string& v, bool attr) {
    std::string out;
    for (char c : v) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += attr ? "&quot;" : "\""; break;
        default: out += c;
        }
    }
    return out;
}

}  // namespace

Node parse(const std::string& text, const std::string& what) {
    std::string body = text;
    // Strip a UTF-8 BOM if present.
    if (body.size() >= 3 &&
        static_cast<unsigned char>(body[0]) == 0xEF &&
        static_cast<unsigned char>(body[1]) == 0xBB &&
        static_cast<unsigned char>(body[2]) == 0xBF)
        body.erase(0, 3);
    Parser p{body, what};
    p.skipMisc();
    if (p.peek() != '<' || p.startsWith("</"))
        p.fail("expected a single XML root element");
    Node root = p.parseElement();
    p.skipMisc();
    if (!p.eof()) p.fail("trailing content after the root element");
    return root;
}

std::string serialise(const Node& node) {
    std::string out = "<" + node.name;
    for (const auto& kv : node.attributes)
        out += " " + kv.first + "=\"" + escape(kv.second, true) + "\"";
    if (node.children.empty() && node.text.empty())
        return out + "/>";
    out += ">";
    out += escape(node.text, false);
    for (const Node& child : node.children) out += serialise(child);
    return out + "</" + node.name + ">";
}

}  // namespace aster::manifest::xml
