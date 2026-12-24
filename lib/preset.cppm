module;
#include <charconv>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

export module preset;

export struct PresetNode {
    int id;
    std::string type;
    std::vector<std::pair<std::string, float>> params;
};

export struct PresetConnection {
    int from;
    int to;        // -1 means "output"
    bool toOutput;
};

// ── helpers (not exported) ──────────────────────────────────────────────────

namespace {

std::string escapeJson(const std::string& s)
{
    std::string out;
    for (char c : s)
    {
        if (c == '"')       out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else                out += c;
    }
    return out;
}

void skipWhitespace(const std::string& json, size_t& pos)
{
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' ||
                                  json[pos] == '\n' || json[pos] == '\r'))
        ++pos;
}

bool expect(const std::string& json, size_t& pos, char c)
{
    skipWhitespace(json, pos);
    if (pos < json.size() && json[pos] == c) { ++pos; return true; }
    return false;
}

std::string parseString(const std::string& json, size_t& pos)
{
    skipWhitespace(json, pos);
    if (pos >= json.size() || json[pos] != '"') return {};
    ++pos; // skip opening quote
    std::string result;
    while (pos < json.size() && json[pos] != '"')
    {
        if (json[pos] == '\\' && pos + 1 < json.size())
        {
            ++pos;
            result += json[pos];
        }
        else
        {
            result += json[pos];
        }
        ++pos;
    }
    if (pos < json.size()) ++pos; // skip closing quote
    return result;
}

float parseNumber(const std::string& json, size_t& pos)
{
    skipWhitespace(json, pos);
    if (pos >= json.size()) throw std::invalid_argument("preset ends early");
    size_t start = pos;
    if (pos < json.size() && (json[pos] == '-' || json[pos] == '+')) ++pos;
    while (pos < json.size() && (json[pos] >= '0' && json[pos] <= '9')) ++pos;
    if (pos < json.size() && json[pos] == '.') { ++pos; }
    while (pos < json.size() && (json[pos] >= '0' && json[pos] <= '9')) ++pos;
    // handle exponent
    if (pos < json.size() && (json[pos] == 'e' || json[pos] == 'E'))
    {
        ++pos;
        if (pos < json.size() && (json[pos] == '-' || json[pos] == '+')) ++pos;
        while (pos < json.size() && (json[pos] >= '0' && json[pos] <= '9')) ++pos;
    }
    // from_chars: stof would follow the process locale. It takes no leading '+'.
    if (json[start] == '+') ++start;
    float value = 0.0f;
    auto [end, ec] = std::from_chars(json.data() + start, json.data() + pos, value);
    if (ec != std::errc{} || end != json.data() + pos)
        throw std::invalid_argument("bad number in preset");
    return value;
}

// shortest form that reads back as the same float, in any locale
std::string formatFloat(float value)
{
    char buf[32];
    auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), value);
    return ec == std::errc{} ? std::string(buf, end) : "0";
}

int parseInt(const std::string& json, size_t& pos)
{
    skipWhitespace(json, pos);
    size_t start = pos;
    if (pos < json.size() && (json[pos] == '-' || json[pos] == '+')) ++pos;
    while (pos < json.size() && (json[pos] >= '0' && json[pos] <= '9')) ++pos;
    std::string numStr = json.substr(start, pos - start);
    return std::stoi(numStr);
}

// Steps over the value of a key this version doesn't know.
void skipValue(const std::string& json, size_t& pos)
{
    skipWhitespace(json, pos);
    int depth = 0;
    size_t start = pos;
    while (pos < json.size())
    {
        char c = json[pos];
        if (depth == 0 && (c == ',' || c == '}' || c == ']'))
        {
            if (pos > start) return;
            break; // no value at all
        }
        if (c == '"')
        {
            parseString(json, pos);
            continue;
        }
        if (c == '{' || c == '[') ++depth;
        if (c == '}' || c == ']') --depth;
        ++pos;
        if (depth == 0 && (c == '}' || c == ']')) return;
    }
    throw std::invalid_argument("bad value in preset");
}

} // anon namespace

// ── serialization ───────────────────────────────────────────────────────────

export std::string serializePreset(const std::vector<PresetNode>& nodes,
                                   const std::vector<PresetConnection>& connections)
{
    std::ostringstream out;
    out.imbue(std::locale::classic()); // no digit grouping in the ids
    out << "{\n  \"nodes\": [\n";

    for (size_t i = 0; i < nodes.size(); ++i)
    {
        const auto& n = nodes[i];
        out << "    { \"id\": " << n.id
            << ", \"type\": \"" << escapeJson(n.type) << "\"";

        if (!n.params.empty())
        {
            out << ", \"params\": { ";
            for (size_t j = 0; j < n.params.size(); ++j)
            {
                if (j > 0) out << ", ";
                out << "\"" << escapeJson(n.params[j].first) << "\": "
                    << formatFloat(n.params[j].second);
            }
            out << " }";
        }

        out << " }";
        if (i + 1 < nodes.size()) out << ",";
        out << "\n";
    }

    out << "  ],\n  \"connections\": [\n";

    for (size_t i = 0; i < connections.size(); ++i)
    {
        const auto& c = connections[i];
        out << "    { \"from\": " << c.from << ", \"to\": ";
        if (c.toOutput)
            out << "\"output\"";
        else
            out << c.to;
        out << " }";
        if (i + 1 < connections.size()) out << ",";
        out << "\n";
    }

    out << "  ]\n}";
    return out.str();
}

// ── deserialization ─────────────────────────────────────────────────────────

static bool parseDocument(const std::string& json,
                          std::vector<PresetNode>& outNodes,
                          std::vector<PresetConnection>& outConnections)
{
    outNodes.clear();
    outConnections.clear();

    size_t pos = 0;
    if (!expect(json, pos, '{')) return false;

    bool sawNodes = false, sawConnections = false;

    // Parse top-level keys
    for (;;)
    {
        skipWhitespace(json, pos);
        if (pos >= json.size()) return false;
        if (json[pos] == '}') { ++pos; break; }

        // skip comma between top-level entries
        if (json[pos] == ',') { ++pos; continue; }

        std::string key = parseString(json, pos);
        if (!expect(json, pos, ':')) return false;

        if (key == "nodes")
        {
            sawNodes = true;
            if (!expect(json, pos, '[')) return false;
            for (;;)
            {
                skipWhitespace(json, pos);
                if (pos >= json.size()) return false;
                if (json[pos] == ']') { ++pos; break; }
                if (json[pos] == ',') { ++pos; continue; }

                // parse node object
                if (!expect(json, pos, '{')) return false;
                PresetNode node{};
                for (;;)
                {
                    skipWhitespace(json, pos);
                    if (pos >= json.size()) return false;
                    if (json[pos] == '}') { ++pos; break; }
                    if (json[pos] == ',') { ++pos; continue; }

                    std::string nkey = parseString(json, pos);
                    if (!expect(json, pos, ':')) return false;

                    if (nkey == "id")
                        node.id = parseInt(json, pos);
                    else if (nkey == "type")
                        node.type = parseString(json, pos);
                    else if (nkey == "params")
                    {
                        if (!expect(json, pos, '{')) return false;
                        for (;;)
                        {
                            skipWhitespace(json, pos);
                            if (pos >= json.size()) return false;
                            if (json[pos] == '}') { ++pos; break; }
                            if (json[pos] == ',') { ++pos; continue; }
                            std::string pname = parseString(json, pos);
                            if (!expect(json, pos, ':')) return false;
                            float pval = parseNumber(json, pos);
                            node.params.push_back({pname, pval});
                        }
                    }
                    else skipValue(json, pos);
                }
                outNodes.push_back(std::move(node));
            }
        }
        else if (key == "connections")
        {
            sawConnections = true;
            if (!expect(json, pos, '[')) return false;
            for (;;)
            {
                skipWhitespace(json, pos);
                if (pos >= json.size()) return false;
                if (json[pos] == ']') { ++pos; break; }
                if (json[pos] == ',') { ++pos; continue; }

                if (!expect(json, pos, '{')) return false;
                PresetConnection conn{};
                conn.to = -1;
                conn.toOutput = false;
                for (;;)
                {
                    skipWhitespace(json, pos);
                    if (pos >= json.size()) return false;
                    if (json[pos] == '}') { ++pos; break; }
                    if (json[pos] == ',') { ++pos; continue; }

                    std::string ckey = parseString(json, pos);
                    if (!expect(json, pos, ':')) return false;

                    if (ckey == "from")
                        conn.from = parseInt(json, pos);
                    else if (ckey == "to")
                    {
                        skipWhitespace(json, pos);
                        conn.toOutput = pos < json.size() && json[pos] == '"';
                        if (!conn.toOutput)
                            conn.to = parseInt(json, pos);
                        else if (parseString(json, pos) != "output")
                            return false;
                    }
                    else skipValue(json, pos);
                }
                outConnections.push_back(conn);
            }
        }
        else skipValue(json, pos);
    }

    return sawNodes && sawConnections;
}

// false on anything malformed, including a file that was cut short
export bool parsePreset(const std::string& json,
                        std::vector<PresetNode>& outNodes,
                        std::vector<PresetConnection>& outConnections)
{
    try {
        return parseDocument(json, outNodes, outConnections);
    } catch (const std::logic_error&) { // not a number, or out of range
        return false;
    }
}
