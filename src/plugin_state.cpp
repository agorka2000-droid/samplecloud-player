#include "plugin_state.h"

#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace scp
{

namespace
{
const char* const kMagic = "SampleCloudPlayer";
const char* const kMidiCc = "midi_cc_";
constexpr int kVersion = 1;

// Locale-independent double <-> text (hosts may set a locale with ',' as decimal separator).
std::string FormatDouble(double v)
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.6f", v);
    for (char* p = buf; *p; ++p)
        if (*p == ',') *p = '.';
    return buf;
}

double ParseDouble(std::string s)
{
    const char point = std::localeconv()->decimal_point[0];
    for (char& c : s)
        if (c == '.' || c == ',') c = point;
    return std::strtod(s.c_str(), nullptr);
}
} // namespace

std::string SerializeState(const PluginState& s)
{
    std::string out;
    out += kMagic;
    out += ' ';
    out += std::to_string(kVersion);
    out += "\npath=";
    out += s.sfzPath;
    out += '\n';
    if (!s.assetId.empty())
    {
        out += "asset=";
        out += s.assetId;
        out += '\n';
    }
    for (const auto& [key, value] : s.params)
    {
        out += key;
        out += '=';
        out += FormatDouble(value);
        out += '\n';
    }
    for (const auto& [cc, key] : s.midiCc)
    {
        out += kMidiCc;
        out += std::to_string(cc);
        out += '=';
        out += key;
        out += '\n';
    }
    for (const std::string& e : s.edits)
    {
        out += "edit=";
        out += e;
        out += '\n';
    }
    return out;
}

bool ParseState(const std::string& text, PluginState& out)
{
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line)) return false;
    if (line.rfind(kMagic, 0) != 0) return false;

    PluginState s;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (key == "path")
            s.sfzPath = value;
        else if (key == "asset")
            s.assetId = value;
        else if (key == "edit")
            s.edits.push_back(value);
        else if (key.rfind(kMidiCc, 0) == 0)
        {
            const int cc = std::atoi(key.c_str() + std::strlen(kMidiCc));
            if (cc >= 0 && cc < 120 && !value.empty()) s.midiCc.emplace_back(cc, value);
        }
        else if (!value.empty())
            s.params.emplace_back(key, ParseDouble(value));
    }
    out = std::move(s);
    return true;
}

} // namespace scp
