// Checks what the Mapping page reads from sfizz: the blocks of a file with their lines, the blocks
// each region was built from, the parser's messages, and the layers (round robin, random,
// keyswitch, release) the page offers to look at one at a time. Exits with 1 on a failure.

#include "key_map.h"

#include <sfizz.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{
int g_failures = 0;

void Check(bool ok, const char* what, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "FAILED line %d: %s\n", line, what);
        ++g_failures;
    }
}
#define CHECK(x) Check((x), #x, __LINE__)

void WriteFile(const std::filesystem::path& p, const std::string& text)
{
    std::ofstream f(p, std::ios::binary);
    f << text;
}
} // namespace

int main()
{
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "scp_mapping_test";
    fs::create_directories(dir);
    WriteFile(dir / "common.sfzh", "<master> ampeg_release=0.5\n");
    WriteFile(dir / "test.sfz",
              "// a test program\n"                                          // 1
              "#define $VOL -3\n"                                            // 2
              "<global> volume=$VOL ampeg_release=0.1\n"                     // 3
              "#include \"common.sfzh\"\n"                                   // 4
              "<group> seq_length=2 lokey=60 hikey=62 pitch_keycenter=61\n" // 5
              "<region> seq_position=1 sample=*sine\n"                       // 6
              "<region> seq_position=2 sample=*saw ampeg_release=1\n"        // 7
              "<group> lorand=0 hirand=0.5 key=64 sw_last=24 sw_label=Soft\n" // 8
              "<region> sample=*sine\n"                                      // 9
              "<region> lorand=0.5 hirand=1 sample=*square\n"               // 10
              "<group> trigger=release key=65\n"                             // 11
              "<region> sample=*noise\n"                                     // 12
              "<region> sample=*sine lovel=200\n"                            // 13: a bad value
              "<region sample=*sine\n");                                     // 14: a broken header

    sfz::Sfizz synth;
    synth.setSampleRate(48000);
    CHECK(synth.loadSfzFile((dir / "test.sfz").string()));

    const auto blocks = synth.getSourceBlocks();
    const auto regions = synth.getRegionSummaries();
    CHECK(regions.size() == 6);
    // global, master (included), 3 groups, 6 regions
    CHECK(blocks.size() == 11);
    if (blocks.size() == 11 && regions.size() == 6)
    {
        CHECK(blocks[0].header == "global" && blocks[0].line == 3);
        CHECK(blocks[0].opcodes.size() == 2 && blocks[0].opcodes[0].name == "volume" && blocks[0].opcodes[0].value == "-3");
        CHECK(blocks[1].header == "master" && blocks[1].line == 1 && fs::path(blocks[1].file).filename() == "common.sfzh");
        CHECK(fs::path(blocks[0].file).filename() == "test.sfz");
        CHECK(blocks[2].header == "group" && blocks[2].line == 5);

        const auto& r1 = regions[1]; // the second round robin
        CHECK(r1.globalBlock == 0 && r1.masterBlock == 1 && r1.groupBlock == 2 && r1.regionBlock == 4);
        CHECK(blocks[size_t(r1.regionBlock)].line == 7);
        CHECK(blocks[size_t(r1.regionBlock)].opcodes.size() == 3 && blocks[size_t(r1.regionBlock)].opcodes[2].name == "ampeg_release");
        CHECK(blocks[size_t(r1.regionBlock)].opcodes[2].line == 7);
        CHECK(r1.sequenceLength == 2 && r1.sequencePosition == 2);
        CHECK(regions[2].groupBlock == 5 && regions[2].swLastLo == 24);

        const scp::LayerAxes axes = scp::AnalyzeLayers(regions);
        CHECK(axes.roundRobins == 2);
        CHECK(axes.randoms.size() == 2);
        CHECK(axes.articulations.size() == 1 && axes.articulations[0].lo == 24 && axes.articulations[0].label == "Soft");
        CHECK(axes.releases);

        scp::LayerChoice c;
        int shown = 0;
        for (const auto& r : regions) shown += scp::RegionInChoice(r, axes, c) ? 1 : 0;
        CHECK(shown == 4); // every note region, no release ones
        c.round = 1;
        CHECK(!scp::RegionInChoice(regions[0], axes, c) && scp::RegionInChoice(regions[1], axes, c));
        CHECK(scp::RegionInChoice(regions[2], axes, c)); // no round robin: in every round
        c.round = -1;
        c.random = 1;
        CHECK(!scp::RegionInChoice(regions[2], axes, c) && scp::RegionInChoice(regions[3], axes, c));
        c.random = -1;
        c.releases = true;
        CHECK(!scp::RegionInChoice(regions[0], axes, c) && scp::RegionInChoice(regions[5], axes, c));
    }

    // the broken header is reported with its line
    bool reported = false;
    for (const auto& m : synth.getParseMessages())
    {
        std::printf("parser: %s line %d: %s\n", fs::path(m.file).filename().string().c_str(), m.line, m.text.c_str());
        if (m.line == 14) reported = true;
    }
    CHECK(reported);

    std::error_code ec;
    fs::remove_all(dir, ec);

    std::printf(g_failures ? "%d check(s) failed\n" : "all checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}
