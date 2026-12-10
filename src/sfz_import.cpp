#include "sfz_import.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <tuple>

namespace scp
{

namespace
{
std::filesystem::path FsPath(const std::string& utf8)
{
#if defined(__cpp_char8_t)
    return std::filesystem::path(reinterpret_cast<const char8_t*>(utf8.c_str()));
#else
    return std::filesystem::u8path(utf8);
#endif
}

std::string Lower(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool IsAlpha(char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }

std::string StemOf(const std::string& utf8Path)
{
    const size_t slash = utf8Path.find_last_of("/\\");
    std::string name = slash == std::string::npos ? utf8Path : utf8Path.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) name.resize(dot);
    return name;
}

/// The name's words: letters and digits between anything else.
std::vector<std::string> Words(const std::string& s)
{
    std::vector<std::string> words;
    std::string w;
    for (char c : s)
    {
        if (IsAlpha(c) || IsDigit(c))
            w += c;
        else if (!w.empty())
        {
            words.push_back(w);
            w.clear();
        }
    }
    if (!w.empty()) words.push_back(w);
    return words;
}

/// A word that is a word then a number ("rr2", "v3"): the number, else -1.
int NumberAfter(const std::string& word, std::initializer_list<const char*> prefixes)
{
    const std::string w = Lower(word);
    for (const char* p : prefixes)
    {
        const std::string ps = p;
        if (w.size() > ps.size() && w.compare(0, ps.size(), ps) == 0 &&
            std::all_of(w.begin() + std::ptrdiff_t(ps.size()), w.end(), [](char c) { return IsDigit(c); }) && w.size() - ps.size() <= 3)
            return std::stoi(w.substr(ps.size()));
    }
    return -1;
}

/// Soft to loud: a dynamic marking, or a numbered layer after them. -1 if the word is neither.
int DynamicRank(const std::string& word)
{
    static const std::map<std::string, int> marks = {{"ppp", 0}, {"pp", 1}, {"p", 2},    {"mp", 3},    {"mf", 4},   {"f", 5},
                                                     {"ff", 6},  {"fff", 7}, {"soft", 2}, {"med", 4}, {"medium", 4}, {"hard", 6},
                                                     {"loud", 6}};
    const auto it = marks.find(Lower(word));
    if (it != marks.end()) return it->second;
    const int n = NumberAfter(word, {"velocity", "layer", "vel", "dyn", "vl", "v"});
    return n >= 0 ? 100 + n : -1;
}

int RoundNumber(const std::string& word) { return NumberAfter(word, {"round", "take", "alt", "seq", "rnd", "rr"}); }

uint32_t U32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
} // namespace

bool IsAudioFile(const std::string& utf8Path)
{
    const size_t dot = utf8Path.find_last_of('.');
    if (dot == std::string::npos) return false;
    const std::string ext = Lower(utf8Path.substr(dot));
    return ext == ".wav" || ext == ".wave" || ext == ".aif" || ext == ".aiff" || ext == ".flac" || ext == ".ogg";
}

int NoteFromName(const std::string& stem, bool c3Is60)
{
    // the last note-looking piece: a letter A-G not inside a word, an optional sharp or flat, an
    // octave from -1 to 9 not followed by another digit
    static const int semis[7] = {9, 11, 0, 2, 4, 5, 7}; // A B C D E F G
    int found = -1;
    for (size_t i = 0; i < stem.size(); ++i)
    {
        const char c = char(std::toupper(static_cast<unsigned char>(stem[i])));
        if (c < 'A' || c > 'G') continue;
        if (i > 0 && IsAlpha(stem[i - 1])) continue;
        size_t j = i + 1;
        int semi = semis[c - 'A'];
        if (j < stem.size() && (stem[j] == '#' || ((stem[j] == 'b' || stem[j] == 's') && j + 1 < stem.size() && (IsDigit(stem[j + 1]) || stem[j + 1] == '-'))))
        {
            semi += stem[j] == 'b' ? -1 : 1;
            ++j;
        }
        bool negative = false;
        if (j < stem.size() && stem[j] == '-' && j + 1 < stem.size() && stem[j + 1] == '1')
        {
            negative = true;
            ++j;
        }
        if (j >= stem.size() || !IsDigit(stem[j])) continue;
        const int octave = negative ? -1 : stem[j] - '0';
        if (negative && stem[j] != '1') continue;
        ++j;
        if (j < stem.size() && IsDigit(stem[j])) continue; // "C64": not a note
        const int note = (octave + (c3Is60 ? 2 : 1)) * 12 + semi;
        if (note >= 0 && note <= 127) found = note;
    }
    return found;
}

int PitchClassFromName(const std::string& stem)
{
    // the last word that is a note name alone: "Piano Eb", "Bass_F#"; capital, so "a" is no A
    int found = -1;
    size_t i = 0;
    while (i < stem.size())
    {
        size_t j = i;
        while (j < stem.size() && stem[j] != ' ' && stem[j] != '_' && stem[j] != '-' && stem[j] != '.') ++j;
        const std::string w = stem.substr(i, j - i);
        if (!w.empty() && w.size() <= 2 && w[0] >= 'A' && w[0] <= 'G' && (w.size() == 1 || w[1] == '#' || w[1] == 'b'))
        {
            static const int semis[7] = {9, 11, 0, 2, 4, 5, 7};
            found = (semis[w[0] - 'A'] + (w.size() == 2 ? (w[1] == '#' ? 1 : -1) : 0) + 12) % 12;
        }
        i = j + 1;
    }
    return found;
}

int FileRootNote(const std::string& utf8Path)
{
    std::ifstream f(FsPath(utf8Path), std::ios::binary);
    unsigned char head[12];
    if (!f.read(reinterpret_cast<char*>(head), 12)) return -1;
    const std::string form(reinterpret_cast<char*>(head), 4), kind(reinterpret_cast<char*>(head + 8), 4);
    if (form == "FORM" && (kind == "AIFF" || kind == "AIFC"))
    {
        // AIFF, big-endian: the INST chunk starts with the base note
        for (int chunks = 0; chunks < 64; ++chunks)
        {
            unsigned char ch[8];
            if (!f.read(reinterpret_cast<char*>(ch), 8)) return -1;
            const uint32_t size = uint32_t(ch[4]) << 24 | uint32_t(ch[5]) << 16 | uint32_t(ch[6]) << 8 | uint32_t(ch[7]);
            if (std::string(reinterpret_cast<char*>(ch), 4) == "INST" && size >= 1)
            {
                char note = 0;
                if (!f.read(&note, 1)) return -1;
                return note >= 0 && note <= 127 ? int(note) : -1;
            }
            f.seekg(std::streamoff(size + (size & 1)), std::ios::cur);
            if (!f) return -1;
        }
        return -1;
    }
    if (form != "RIFF" || kind != "WAVE") return -1;
    for (int chunks = 0; chunks < 64; ++chunks)
    {
        unsigned char ch[8];
        if (!f.read(reinterpret_cast<char*>(ch), 8)) return -1;
        const uint32_t size = U32(ch + 4);
        if (std::string(reinterpret_cast<char*>(ch), 4) == "smpl" && size >= 36)
        {
            unsigned char smpl[36];
            if (!f.read(reinterpret_cast<char*>(smpl), 36)) return -1;
            const uint32_t note = U32(smpl + 12);
            return note <= 127 ? int(note) : -1;
        }
        f.seekg(std::streamoff(size + (size & 1)), std::ios::cur);
        if (!f) return -1;
    }
    return -1;
}

ImportPlan PlanImport(const std::vector<std::string>& utf8Paths, bool c3Is60)
{
    ImportPlan plan;
    plan.c3Is60 = c3Is60;
    std::set<std::string> seen;
    for (const auto& p : utf8Paths)
    {
        if (!IsAudioFile(p) || !seen.insert(p).second) continue;
        ImportSample s;
        s.path = p;
        s.stem = StemOf(p);
        s.fileRoot = FileRootNote(p);
        plan.samples.push_back(std::move(s));
    }
    std::sort(plan.samples.begin(), plan.samples.end(), [](const ImportSample& a, const ImportSample& b) { return a.stem < b.stem; });
    // the files' own notes count only if they differ: many files say 60 whatever they hold
    std::set<int> fileRoots;
    for (const auto& s : plan.samples) fileRoots.insert(s.fileRoot);
    plan.useFileRoots = !fileRoots.count(-1) && (fileRoots.size() > 1 || plan.samples.size() == 1);
    LayOut(plan);
    return plan;
}

void LayOut(ImportPlan& plan)
{
    auto& ss = plan.samples;
    // the note: set by hand, else from the name (again: the numbering may have changed), else
    // a detected pitch, else the file's. A note name without an octave ("Piano Eb") picks the
    // octave of the detected or the file's note, else the one from middle C; it counts alone only
    // if every sample left without a note has one, so a stray capital in a drum's name does not.
    auto hintOf = [&](const ImportSample& s) { return s.pitchHint >= 0 ? s.pitchHint : (plan.useFileRoots ? s.fileRoot : -1); };
    bool classesAlone = true;
    for (const auto& s : ss)
        if (s.from != ImportSample::From::User && NoteFromName(s.stem, plan.c3Is60) < 0 && hintOf(s) < 0 && PitchClassFromName(s.stem) < 0)
            classesAlone = false;
    for (auto& s : ss)
    {
        if (s.from == ImportSample::From::User) continue;
        const int n = NoteFromName(s.stem, plan.c3Is60), pc = PitchClassFromName(s.stem), hint = hintOf(s);
        if (n >= 0)
        {
            s.root = n;
            s.from = ImportSample::From::Name;
        }
        else if (pc >= 0 && (hint >= 0 || classesAlone))
        {
            // the note of that name nearest the hint (or middle C)
            const int near = hint >= 0 ? hint : 66;
            int best = pc;
            for (int k = pc; k <= 127; k += 12)
                if (std::abs(k - near) < std::abs(best - near)) best = k;
            s.root = best;
            s.from = ImportSample::From::Name;
        }
        else if (s.pitchHint >= 0)
        {
            s.root = s.pitchHint;
            s.from = ImportSample::From::Detected;
        }
        else if (plan.useFileRoots && s.fileRoot >= 0)
        {
            s.root = s.fileRoot;
            s.from = ImportSample::From::File;
        }
        else
        {
            s.root = -1;
            s.from = ImportSample::From::Order;
        }
    }
    // velocity layers and rounds from the words of the name
    bool anyDynamic = false;
    for (auto& s : ss)
    {
        s.dynamic.clear();
        s.dynamicRank = 4; // no marking: "mf"
        for (const auto& w : Words(s.stem))
        {
            const int rank = DynamicRank(w);
            if (rank >= 0)
            {
                s.dynamic = w;
                s.dynamicRank = rank;
                anyDynamic = true;
            }
        }
    }
    std::vector<int> ranks;
    for (const auto& s : ss) ranks.push_back(s.dynamicRank);
    std::sort(ranks.begin(), ranks.end());
    ranks.erase(std::unique(ranks.begin(), ranks.end()), ranks.end());
    plan.layers = anyDynamic ? int(ranks.size()) : 1;
    auto layerOf = [&](const ImportSample& s) { return anyDynamic ? int(std::lower_bound(ranks.begin(), ranks.end(), s.dynamicRank) - ranks.begin()) : 0; };

    // no notes anywhere: one key each from C2, a drum kit; the same name in other layers or
    // rounds shares its key. Samples without a note among ones with: the keys above them.
    plan.drumKit = std::none_of(ss.begin(), ss.end(), [](const ImportSample& s) { return s.root >= 0; });
    {
        auto base = [&](const ImportSample& s) {
            std::string b;
            for (const auto& w : Words(s.stem))
                if (DynamicRank(w) < 0 && RoundNumber(w) < 0) b += Lower(w) + " ";
            return b;
        };
        int next = 36;
        if (!plan.drumKit)
            for (const auto& s : ss)
                if (s.root >= 0) next = std::max(next, s.root + 1);
        std::map<std::string, int> keys;
        for (auto& s : ss)
        {
            if (s.root >= 0) continue;
            const std::string b = base(s);
            auto it = keys.find(b);
            if (it == keys.end()) it = keys.emplace(b, std::min(next++, 127)).first;
            s.root = it->second;
            s.from = ImportSample::From::Order;
        }
    }

    // keys: each note to halfway to its neighbours, the ends an octave out (all of the keyboard
    // for a single note); every layer of a note gets the same keys. A drum kit: its own key.
    std::vector<int> roots;
    for (const auto& s : ss) roots.push_back(s.root);
    std::sort(roots.begin(), roots.end());
    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    for (auto& s : ss)
    {
        if (plan.drumKit)
        {
            s.lokey = s.hikey = s.root;
            continue;
        }
        const size_t j = size_t(std::lower_bound(roots.begin(), roots.end(), s.root) - roots.begin());
        if (roots.size() == 1)
        {
            s.lokey = 0;
            s.hikey = 127;
            continue;
        }
        s.lokey = j == 0 ? std::max(0, s.root - 12) : (roots[j - 1] + s.root) / 2 + 1;
        s.hikey = j + 1 == roots.size() ? std::min(127, s.root + 12) : (s.root + roots[j + 1]) / 2;
    }
    // velocities: the layers a note has split 1..127 evenly (a note with one sample: all of it)
    std::map<int, std::vector<int>> noteLayers;
    for (const auto& s : ss) noteLayers[s.root].push_back(layerOf(s));
    for (auto& [note, ls] : noteLayers)
    {
        std::sort(ls.begin(), ls.end());
        ls.erase(std::unique(ls.begin(), ls.end()), ls.end());
    }
    for (auto& s : ss)
    {
        const auto& ls = noteLayers[s.root];
        const int n = int(ls.size()), l = int(std::lower_bound(ls.begin(), ls.end(), layerOf(s)) - ls.begin());
        s.lovel = l * 127 / n + 1;
        s.hivel = (l + 1) * 127 / n;
    }
    // rounds: the files on the same key and layer take turns, by their number, else their name
    std::map<std::pair<int, int>, std::vector<size_t>> cells;
    for (size_t i = 0; i < ss.size(); ++i) cells[{ss[i].root, layerOf(ss[i])}].push_back(i);
    plan.maxRounds = 1;
    for (auto& [cell, idx] : cells)
    {
        auto roundOf = [&](size_t i) {
            int r = -1;
            for (const auto& w : Words(ss[i].stem)) r = std::max(r, RoundNumber(w));
            return r;
        };
        std::sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return std::make_tuple(roundOf(a), ss[a].stem) < std::make_tuple(roundOf(b), ss[b].stem); });
        for (size_t k = 0; k < idx.size(); ++k)
        {
            ss[idx[k]].round = int(k);
            ss[idx[k]].rounds = int(idx.size());
        }
        plan.maxRounds = std::max(plan.maxRounds, int(idx.size()));
    }
}

std::string ImportSfzText(const ImportPlan& plan, const std::vector<std::string>& samplePaths, const std::string& name)
{
    std::string t = "// " + name + "\n// Made with SampleCloud Player from " + std::to_string(plan.samples.size()) +
                    (plan.samples.size() == 1 ? " sample" : " samples") + ".\n\n";
    // who made the samples, where their licenses ask for it (or say it)
    std::vector<std::string> credits;
    for (const auto& s : plan.samples)
        if (!s.credit.empty() && std::find(credits.begin(), credits.end(), s.credit) == credits.end()) credits.push_back(s.credit);
    if (!credits.empty())
    {
        t += "// Samples:\n";
        for (const auto& c : credits) t += "//   " + c + "\n";
        t += "\n";
    }
    t += plan.drumKit ? "<global> loop_mode=one_shot ampeg_release=0.05\n" : "<global> ampeg_release=0.3\n";
    // a group per velocity layer, softest first
    std::map<std::pair<int, std::string>, std::vector<size_t>> layers; // (rank, marking)
    for (size_t i = 0; i < plan.samples.size(); ++i) layers[{plan.samples[i].dynamicRank, plan.samples[i].dynamic}].push_back(i);
    for (const auto& [layer, idx] : layers)
    {
        t += "\n<group>";
        if (plan.layers > 1 && !layer.second.empty()) t += " // " + layer.second; // sfizz has no group_label
        t += "\n";
        std::vector<size_t> order = idx;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return std::make_tuple(plan.samples[a].root, plan.samples[a].round) < std::make_tuple(plan.samples[b].root, plan.samples[b].round);
        });
        for (size_t i : order)
        {
            const auto& s = plan.samples[i];
            t += "<region> sample=" + (i < samplePaths.size() ? samplePaths[i] : s.path) + " lokey=" + std::to_string(s.lokey) +
                 " hikey=" + std::to_string(s.hikey) + " pitch_keycenter=" + std::to_string(s.root);
            if (s.lovel > 1 || s.hivel < 127) t += " lovel=" + std::to_string(s.lovel) + " hivel=" + std::to_string(s.hivel);
            if (s.rounds > 1) t += " seq_length=" + std::to_string(s.rounds) + " seq_position=" + std::to_string(s.round + 1);
            t += "\n";
        }
    }
    return t;
}

std::string SafeFileName(const std::string& name)
{
    std::string s;
    for (char c : name)
        s += (std::string("/\\:*?\"<>|").find(c) != std::string::npos || static_cast<unsigned char>(c) < 32) ? '_' : c;
    while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    return s.empty() ? std::string("New instrument") : s;
}

std::string CreateInstrument(const ImportPlan& plan, const std::string& parentUtf8, const std::string& name, bool copySamples, std::string& error,
                             const std::function<bool(size_t, size_t)>& progress)
{
    namespace fs = std::filesystem;
    if (plan.samples.empty())
    {
        error = "No samples to make it from.";
        return {};
    }
    const std::string safe = SafeFileName(name);
    std::error_code ec;
    const fs::path parent = FsPath(parentUtf8);
    fs::path folder = parent / FsPath(safe);
    std::string folderName = safe;
    for (int n = 2; fs::exists(folder, ec) && n < 1000; ++n)
    {
        folderName = safe + " " + std::to_string(n);
        folder = parent / FsPath(folderName);
    }
    if (!fs::create_directories(folder, ec) || ec)
    {
        error = "Could not make the folder " + folder.u8string() + ".";
        return {};
    }
    // a folder left half made is taken away again
    auto fail = [&](const std::string& why) {
        error = why;
        fs::remove_all(folder, ec);
        return std::string();
    };
    std::vector<std::string> paths;
    std::set<std::string> taken;
    for (const auto& s : plan.samples)
    {
        if (progress && !progress(paths.size(), plan.samples.size())) return fail("Cancelled.");
        const fs::path src = FsPath(s.path);
        if (copySamples)
        {
            fs::create_directories(folder / "samples", ec);
            // the same file name from two folders: the second one numbered
            const std::string stem = SafeFileName(s.stem), ext = src.extension().u8string();
            std::string file = stem + ext;
            for (int n = 2; taken.count(Lower(file)); ++n) file = stem + " " + std::to_string(n) + ext;
            taken.insert(Lower(file));
            fs::copy_file(src, folder / "samples" / FsPath(file), fs::copy_options::overwrite_existing, ec);
            if (ec) return fail("Could not copy " + src.filename().u8string() + ": " + ec.message());
            paths.push_back("samples/" + file);
        }
        else
        {
            // where it is: relative to the instrument if it can be, else the whole path
            fs::path rel = fs::relative(src, folder, ec);
            std::string p = (!ec && !rel.empty() ? rel : fs::absolute(src, ec)).generic_u8string();
            paths.push_back(p);
        }
    }
    const fs::path sfz = folder / FsPath(folderName + ".sfz");
    {
        std::ofstream out(sfz, std::ios::binary | std::ios::trunc);
        out << ImportSfzText(plan, paths, folderName);
        if (!out)
        {
            out.close();
            return fail("Could not write " + sfz.u8string() + ".");
        }
    }
    if (progress) progress(paths.size(), plan.samples.size());
    return sfz.u8string();
}

} // namespace scp
