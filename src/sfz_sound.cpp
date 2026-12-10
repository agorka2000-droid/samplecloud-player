#include "sfz_sound.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>

namespace scp
{

namespace
{
bool StartsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }

/// "eg" then a digit, "lfo" then a digit, ...
bool NumberedPrefix(std::string_view s, std::string_view p) { return StartsWith(s, p) && s.size() > p.size() && IsDigit(s[p.size()]); }

std::vector<SoundParam> EnvelopeParams(const char* prefix, bool depth, float depthRange)
{
    // the names live as long as the program (a deque keeps them in place): built once, below
    static std::deque<std::string> names;
    auto n = [&](const char* suffix) {
        names.push_back(std::string(prefix) + suffix);
        return names.back().c_str();
    };
    std::vector<SoundParam> p;
    if (depth)
        p.push_back({n("depth"), "DEPTH", "Depth", 0.0f, -depthRange, depthRange, SoundScale::Linear, "cents",
                     "How far the envelope moves it at its top, in cents (1200 = an octave). 0: the envelope does nothing."});
    p.push_back({n("delay"), "DLY", "Delay", 0.0f, 0.0f, 10.0f, SoundScale::Time, "s", "Time before the envelope starts."});
    p.push_back({n("attack"), "ATK", "Attack", 0.0f, 0.0f, 10.0f, SoundScale::Time, "s", "Time to rise to the top."});
    p.push_back({n("hold"), "HLD", "Hold", 0.0f, 0.0f, 10.0f, SoundScale::Time, "s", "Time it stays at the top."});
    p.push_back({n("decay"), "DEC", "Decay", 0.0f, 0.0f, 20.0f, SoundScale::Time, "s", "Time to fall to the sustain level."});
    p.push_back({n("sustain"), "SUS", "Sustain", 100.0f, 0.0f, 100.0f, SoundScale::Linear, "%", "The level it stays at while the key is held."});
    p.push_back({n("release"), "REL", "Release", 0.001f, 0.0f, 20.0f, SoundScale::Time, "s", "Time to fall to nothing after the key is let go."});
    return p;
}
} // namespace

const std::vector<ModuleSpec>& Modules()
{
    static const std::vector<ModuleSpec> modules = [] {
        std::vector<ModuleSpec> m(kModuleCount);
        m[kAmpEnv] = {"Amp envelope", "Amp env", "How loud a note is over time: ampeg_*", true, EnvelopeParams("ampeg_", false, 0)};
        m[kFilter] = {"Filter",
                      "Filter",
                      "The first filter: fil_type, cutoff, resonance, fil_keytrack, fil_veltrack",
                      false,
                      {{"cutoff", "CUT", "Cutoff", 0.0f, 20.0f, 20000.0f, SoundScale::Frequency, "Hz", "Where the filter starts to cut."},
                       {"resonance", "RES", "Resonance", 0.0f, 0.0f, 40.0f, SoundScale::Linear, "dB", "A peak at the cutoff."},
                       {"fil_keytrack", "KEY", "Key tracking", 0.0f, 0.0f, 1200.0f, SoundScale::Linear, "cents",
                        "How far the cutoff follows the key, in cents per key: 100 follows it exactly."},
                       {"fil_veltrack", "VEL", "Velocity tracking", 0.0f, -9600.0f, 9600.0f, SoundScale::Linear, "cents",
                        "How far the cutoff moves at full velocity, in cents."}}};
        m[kFilterEnv] = {"Filter envelope", "Filter env", "Moves the filter's cutoff over time: fileg_*", true, EnvelopeParams("fileg_", true, 9600)};
        m[kPitchEnv] = {"Pitch envelope", "Pitch env", "Moves the pitch over time: pitcheg_*", true, EnvelopeParams("pitcheg_", true, 2400)};
        m[kAmplifier] = {"Volume and pan",
                         "Volume",
                         "Volume, pan, velocity response: volume, pan, amp_veltrack, ...",
                         false,
                         {{"volume", "VOL", "Volume", 0.0f, -48.0f, 12.0f, SoundScale::Linear, "dB", "Loudness in dB."},
                          {"pan", "PAN", "Pan", 0.0f, -100.0f, 100.0f, SoundScale::Linear, "", "-100 left, 100 right."},
                          {"amp_veltrack", "VEL", "Velocity tracking", 100.0f, 0.0f, 100.0f, SoundScale::Linear, "%",
                           "How much softer soft notes are: 0 = every velocity as loud."}}};
        m[kFilter2] = {"Filter 2", "Filter 2", "The second filter: fil2_type, cutoff2, resonance2, ...", false, {}};
        m[kLfo] = {"LFO", "LFO", "Low-frequency oscillators: lfoN_*, amplfo_*, fillfo_*, pitchlfo_*", false, {}};
        m[kFlexEg] = {"Flex envelope", "Flex EG", "Multi-stage envelopes: egN_*", false, {}};
        m[kEq] = {"EQ", "EQ", "Equalizer bands: eqN_*", false, {}};
        return m;
    }();
    return modules;
}

std::string CanonicalOpcode(std::string_view s)
{
    if (s == "filtype") return "fil_type";
    if (StartsWith(s, "fil1_")) return "fil_" + std::string(s.substr(5));
    for (std::string_view base : {std::string_view("cutoff"), std::string_view("resonance")})
        if (StartsWith(s, base) && s.size() > base.size() && s[base.size()] == '1' &&
            (s.size() == base.size() + 1 || !IsDigit(s[base.size() + 1])))
            return std::string(base) + std::string(s.substr(base.size() + 1));
    for (std::string_view eg : {std::string_view("ampeg_velto"), std::string_view("fileg_velto"), std::string_view("pitcheg_velto")})
        if (StartsWith(s, eg)) return std::string(eg.substr(0, eg.size() - 2)) + "2" + std::string(s.substr(eg.size()));
    return std::string(s);
}

int ModuleOf(std::string_view name)
{
    const std::string c = CanonicalOpcode(name);
    const std::string_view s = c;
    if (StartsWith(s, "ampeg_")) return kAmpEnv;
    if (StartsWith(s, "fileg_")) return kFilterEnv;
    if (StartsWith(s, "pitcheg_")) return kPitchEnv;
    if (StartsWith(s, "fil2_") || StartsWith(s, "cutoff2") || StartsWith(s, "resonance2")) return kFilter2;
    if (StartsWith(s, "fil_") || StartsWith(s, "cutoff") || StartsWith(s, "resonance")) return kFilter;
    if (StartsWith(s, "amplfo_") || StartsWith(s, "fillfo_") || StartsWith(s, "pitchlfo_") || NumberedPrefix(s, "lfo")) return kLfo;
    if (NumberedPrefix(s, "eg")) return kFlexEg;
    if (NumberedPrefix(s, "eq")) return kEq;
    if (s == "volume" || s == "gain" || s == "amplitude" || s == "pan" || s == "width" || s == "position" || StartsWith(s, "volume_") ||
        StartsWith(s, "gain_") || StartsWith(s, "amplitude_") || StartsWith(s, "pan_") || StartsWith(s, "width_") ||
        StartsWith(s, "position_") || StartsWith(s, "amp_"))
        return kAmplifier;
    return -1;
}

const char* LevelName(int level)
{
    switch (level)
    {
    case kRegion: return "region";
    case kGroup: return "group";
    case kMaster: return "master";
    case kGlobal: return "global";
    default: return "default";
    }
}

Chain ChainOf(const sfz::Sfizz::RegionSummary& r) { return {r.regionBlock, r.groupBlock, r.masterBlock, r.globalBlock}; }

int FindInBlock(const sfz::Sfizz::SourceBlock& block, std::string_view canonical)
{
    for (size_t i = block.opcodes.size(); i-- > 0;)
        if (CanonicalOpcode(block.opcodes[i].name) == canonical) return int(i);
    return -1;
}

Found FindValue(const ProgramMap& prog, const Chain& chain, int fromLevel, std::string_view canonical)
{
    for (int lv = std::max(fromLevel, 0); lv < kLevelCount; ++lv)
    {
        const int b = chain[size_t(lv)];
        if (b < 0 || b >= int(prog.blocks.size())) continue;
        const int i = FindInBlock(prog.blocks[size_t(b)], canonical);
        if (i >= 0) return {lv, b, i};
    }
    return {};
}

TextEdit SetOpcodeEdit(const ProgramMap& prog, int block, std::string_view canonical, const std::string& value)
{
    TextEdit e;
    if (block < 0 || block >= int(prog.blocks.size())) return e;
    const auto& b = prog.blocks[size_t(block)];
    const int i = FindInBlock(b, canonical);
    if (i >= 0)
    {
        // written there already: its value changes
        const auto& op = b.opcodes[size_t(i)];
        e.file = op.file.empty() ? b.file : op.file;
        e.line = op.valueLine;
        e.column = op.valueColumn;
        e.endLine = op.valueEndLine;
        e.endColumn = op.valueEndColumn;
        e.expect = op.value;
        e.text = value;
        return e;
    }
    // a new one: next to its module's others in the block, or right after the header
    e.file = b.file;
    e.line = e.endLine = b.endLine;
    e.column = e.endColumn = b.endColumn;
    e.expect.clear();
    const int module = ModuleOf(canonical);
    for (size_t k = b.opcodes.size(); k-- > 0;)
    {
        const auto& op = b.opcodes[k];
        if (op.file.empty() && module >= 0 && ModuleOf(op.name) == module)
        {
            e.line = e.endLine = op.valueEndLine;
            e.column = e.endColumn = op.valueEndColumn;
            break;
        }
    }
    e.text = " " + std::string(canonical) + "=" + value;
    return e;
}

TextEdit RemoveOpcodeEdit(const ProgramMap& prog, int block, std::string_view canonical)
{
    TextEdit e;
    if (block < 0 || block >= int(prog.blocks.size())) return e;
    const auto& b = prog.blocks[size_t(block)];
    const int i = FindInBlock(b, canonical);
    if (i < 0) return e;
    const auto& op = b.opcodes[size_t(i)];
    e.file = op.file.empty() ? b.file : op.file;
    e.line = op.line;
    e.column = op.column;
    e.endLine = op.valueEndLine;
    e.endColumn = op.valueEndColumn;
    e.expect = op.name + "=" + op.value;
    e.eatSpace = true;
    return e;
}

namespace
{
/// The byte offset of (line from 1, column from 0); npos if the line is not there or is shorter.
size_t Offset(const std::string& s, int line, int column)
{
    if (line < 1 || column < 0) return std::string::npos;
    size_t start = 0;
    for (int l = 1; l < line; ++l)
    {
        start = s.find('\n', start);
        if (start == std::string::npos) return std::string::npos;
        ++start;
    }
    size_t end = s.find('\n', start);
    if (end == std::string::npos) end = s.size();
    if (end > start && s[end - 1] == '\r') --end; // sfizz reads in text mode: no '\r' in its columns
    return start + size_t(column) <= end ? start + size_t(column) : std::string::npos;
}

bool IsBlank(char c) { return c == ' ' || c == '\t'; }
} // namespace

bool ApplyTextEdit(std::string& content, const TextEdit& e, std::string& error) { return ApplyTextEdits(content, {e}, error); }

bool ApplyTextEdits(std::string& content, const std::vector<TextEdit>& edits, std::string& error)
{
    // every range is found and checked in the text as it is, then they are applied from the end
    // of the file back, so the ones before stay where they were
    struct Range
    {
        size_t a, b;
        const TextEdit* e;
    };
    std::vector<Range> ranges;
    for (const TextEdit& e : edits)
    {
        if (e.file.empty()) continue;
        size_t a = Offset(content, e.line, e.column);
        size_t b = Offset(content, e.endLine, e.endColumn);
        if (a == std::string::npos || b == std::string::npos || b < a)
        {
            error = "The file has changed since it was read.";
            return false;
        }
        if (content.compare(a, b - a, e.expect) != 0)
        {
            const std::string there = content.substr(a, std::min<size_t>(b - a, 60));
            error = there.find('$') != std::string::npos ? "It is written with a $variable there; change it in the text editor."
                                                         : "The file has changed since it was read.";
            return false;
        }
        if (e.eatSpace)
        {
            if (a > 0 && IsBlank(content[a - 1]))
                while (a > 0 && IsBlank(content[a - 1])) --a;
            else
                while (b < content.size() && IsBlank(content[b])) ++b;
        }
        ranges.push_back({a, b, &e});
    }
    // an insertion that a removal's blanks swallowed goes just before the removed text
    for (Range& ins : ranges)
        if (ins.a == ins.b)
            for (const Range& r : ranges)
                if (r.b > r.a && ins.a > r.a && ins.a < r.b) ins.a = ins.b = r.a;
    std::sort(ranges.begin(), ranges.end(), [](const Range& x, const Range& y) { return x.a != y.a ? x.a > y.a : (x.b - x.a) > (y.b - y.a); });
    for (size_t i = 1; i < ranges.size(); ++i)
        if (ranges[i].b > ranges[i - 1].a && ranges[i].b > ranges[i].a && ranges[i - 1].b > ranges[i - 1].a)
        {
            error = "Two changes to the same text.";
            return false;
        }
    for (const Range& r : ranges) content.replace(r.a, r.b - r.a, r.e->text);
    return true;
}

std::vector<TextEdit> SetOpcodesEdits(const ProgramMap& prog, int block, const std::vector<std::pair<std::string, std::string>>& values,
                                      const std::vector<std::string>& removes)
{
    std::vector<TextEdit> edits;
    if (block < 0 || block >= int(prog.blocks.size())) return edits;
    const auto& b = prog.blocks[size_t(block)];
    for (const auto& name : removes)
        for (size_t i = 0; i < b.opcodes.size(); ++i)
            if (CanonicalOpcode(b.opcodes[i].name) == name)
            {
                // every one of them, not just the last
                const auto& op = b.opcodes[i];
                TextEdit e;
                e.file = op.file.empty() ? b.file : op.file;
                e.line = op.line;
                e.column = op.column;
                e.endLine = op.valueEndLine;
                e.endColumn = op.valueEndColumn;
                e.expect = op.name + "=" + op.value;
                e.eatSpace = true;
                edits.push_back(std::move(e));
            }
    // the new ones go after the block's last opcode that stays, so they count over what is there
    int anchorLine = b.endLine, anchorColumn = b.endColumn;
    for (const auto& op : b.opcodes)
    {
        if (!op.file.empty()) continue;
        if (std::find(removes.begin(), removes.end(), CanonicalOpcode(op.name)) != removes.end()) continue;
        anchorLine = op.valueEndLine;
        anchorColumn = op.valueEndColumn;
    }
    std::string added;
    for (const auto& [name, value] : values)
    {
        const int i = FindInBlock(b, name);
        if (i >= 0)
        {
            TextEdit e = SetOpcodeEdit(prog, block, name, value);
            if (e.expect != value) edits.push_back(std::move(e));
        }
        else
            added += " " + name + "=" + value;
    }
    if (!added.empty())
    {
        TextEdit e;
        e.file = b.file;
        e.line = e.endLine = anchorLine;
        e.column = e.endColumn = anchorColumn;
        e.text = added;
        edits.push_back(std::move(e));
    }
    return edits;
}

std::string FormatOpcodeValue(float v, const SoundParam& p)
{
    char buf[32];
    if (p.scale == SoundScale::Time)
        std::snprintf(buf, sizeof buf, "%.4g", double(v < 0.0005f ? 0.0f : v));
    else if (p.scale == SoundScale::Frequency || std::string_view(p.unit) == "cents")
        std::snprintf(buf, sizeof buf, "%.0f", double(v));
    else
        std::snprintf(buf, sizeof buf, "%.1f", double(v));
    std::string s = buf;
    if (s.find('.') != std::string::npos && s.find('e') == std::string::npos)
    {
        while (s.back() == '0') s.pop_back();
        if (s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

float ParseOpcodeValue(const std::string& s, float fallback)
{
    const char* p = s.c_str();
    char* end = nullptr;
    const float v = std::strtof(p, &end);
    return end == p || !std::isfinite(v) ? fallback : v;
}

std::vector<TreeNode> BuildTree(const ProgramMap& prog)
{
    std::vector<TreeNode> nodes;
    std::map<std::pair<int, int>, int> index; // (level, block) -> node
    auto node = [&](int level, int block, int parent) {
        const auto key = std::make_pair(level, block);
        const auto it = index.find(key);
        if (it != index.end()) return it->second;
        TreeNode n;
        n.level = level;
        n.block = block;
        n.parent = parent;
        if (block >= 0 && block < int(prog.blocks.size()))
            for (const auto& op : prog.blocks[size_t(block)].opcodes)
            {
                const int m = ModuleOf(op.name);
                if (m >= 0) n.set[size_t(m)]++;
            }
        const int id = int(nodes.size());
        nodes.push_back(std::move(n));
        if (parent >= 0) nodes[size_t(parent)].children.push_back(id);
        index.emplace(key, id);
        return id;
    };
    for (size_t i = 0; i < prog.regions.size(); ++i)
    {
        const Chain chain = ChainOf(prog.regions[i]);
        int parent = -1;
        for (int lv = kGlobal; lv >= kGroup; --lv)
            if (chain[size_t(lv)] >= 0) parent = node(lv, chain[size_t(lv)], parent);
        const int r = node(kRegion, chain[kRegion] >= 0 ? chain[kRegion] : -1 - int(i), parent);
        nodes[size_t(r)].region = int(i);
        for (int n = r; n >= 0; n = nodes[size_t(n)].parent)
        {
            nodes[size_t(n)].regions++;
            if (nodes[size_t(n)].firstRegion < 0) nodes[size_t(n)].firstRegion = int(i);
        }
    }
    return nodes;
}

} // namespace scp
